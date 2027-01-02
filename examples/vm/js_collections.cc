// rivr - JavaScript collections, buffers, proxies, iterators and the functions of Object
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Map & Set Builtins ---

// The items that a collection is made of go through its method add or set (ECMA-262 24.1.1.2)
void fillCollection(JSRuntime* rt, JSVal coll, JSVal items) {
  const bool pairs = asNativeVal<JSMap, NK_MAP>(coll) || asNativeVal<JSWeakMap, NK_WEAKMAP>(coll);
  JSVal roots[4] = {coll, rt->getProp(coll, rt->internProp(pairs ? "set" : "add")), JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  if (!rt->isCallable(roots[1]))
    rt->throwTypeError(std::string("'") + rt->toString(roots[1]) + "' returned for property '" + (pairs ? "set" : "add") + "' of a collection is not a function");
  const JSNativeFn own = isTag(roots[1], TAG_FUNC) ? asPtr<JSClosure>(roots[1])->native : nullptr;
  const bool direct = own == natMapSet || own == natSetAdd || own == natWeakMapSet || own == natWeakSetAdd;
  forEachItem(rt, items, [&](JSVal item) {
    roots[2] = item;
    if (pairs) {
      if (!isObjectLike(item))
        rt->throwTypeError("Iterator value " + rt->toString(item) + " is not an entry object");
      const JSVal key = rt->getElem(item, fromNum(0.0));
      roots[3] = rt->getElem(item, fromNum(1.0));
      roots[2] = key;
    }
    if (direct)
      own(rt, roots[0], roots + 2, pairs ? 2 : 1);
    else
      rt->call(roots[1], roots[0], roots + 2, pairs ? 2 : 1);
  });
  rt->gcTop = gf.prev;
}

[[gnu::noinline, gnu::cold]] JSVal natMapCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->maybeGC();
  JSObject* o = rt->newObject(0, rt->mapProto);
  attachNative<JSMap, NK_MAP>(o);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (n && !isNullish(a[0]))
    fillCollection(rt, ov, a[0]);
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] JSVal natMapGetOrInsert(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* m = asNativeVal<JSMap, NK_MAP>(th);
  if (!m)
    rt->throwTypeError("Map.prototype.getOrInsert called on non-Map");
  JSVal k = n > 0 ? a[0] : JS_UNDEF;
  if (isNum(k) && asNum(k) == 0.0)
    k = fromNum(0.0);
  int64_t idx = m->findIdx(k);
  if (idx >= 0)
    return m->entries[(size_t)idx].second;
  JSVal v = n > 1 ? a[1] : JS_UNDEF;
  m->set(k, v);
  if (isHeapVal(k) || isHeapVal(v))
    JSRuntime::wbObj(asPtr<JSObject>(th));
  return v;
}

[[gnu::noinline, gnu::cold]] JSVal natMapGetOrInsertComputed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* m = asNativeVal<JSMap, NK_MAP>(th);
  if (!m)
    rt->throwTypeError("Map.prototype.getOrInsertComputed called on non-Map");
  const JSVal cb = n > 1 ? rt->asFunc(a[1]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Map.prototype.getOrInsertComputed requires a callback function");
  JSVal k = a[0];
  if (isNum(k) && asNum(k) == 0.0)
    k = fromNum(0.0);
  int64_t idx = m->findIdx(k);
  if (idx >= 0)
    return m->entries[(size_t)idx].second;
  JSVal roots[3] = {th, k, cb};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSVal v = rt->call(roots[2], JS_UNDEF, &roots[1], 1);
  m->set(roots[1], v);
  if (isHeapVal(roots[1]) || isHeapVal(v))
    JSRuntime::wbObj(asPtr<JSObject>(th));
  rt->gcTop = gf.prev;
  return v;
}

JSVal mapEntriesArr(JSRuntime* rt, JSVal th) {
  JSArray* out = rt->newArray(0);
  JSVal ov = fromPtr(TAG_ARR, out);
  JSVal roots[2] = {th, ov};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (auto* m = asNativeVal<JSMap, NK_MAP>(th)) {
    rt->arrEnsure(out, m->count);
    for (u32 i = 0; i < m->entLen; i++) {
      if (!m->alive[i])
        continue;
      JSArray* pair = rt->newArray(2);
      pair->data[0] = m->entries[i].first;
      pair->data[1] = m->entries[i].second;
      rt->arrAppend(out, fromPtr(TAG_ARR, pair));
    }
  }
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natMapForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* m = asNativeVal<JSMap, NK_MAP>(th);
  if (!m)
    rt->throwTypeError("Map.prototype.forEach called on incompatible receiver");
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Map.prototype.forEach callback is not a function");
  JSVal thisArg = n > 1 ? a[1] : JS_UNDEF;
  JSVal roots[3] = {th, cb, thisArg};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  TableCursor at = m->begin();
  for (u32 i; (i = m->next(at)) != ~0u;) {
    JSVal ca[3] = {m->entries[i].second, m->entries[i].first, th};
    rt->call(cb, thisArg, ca, 3);
  }
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

JSVal natMapGroupBy(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n > 1 ? rt->asFunc(a[1]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Map.groupBy requires an iterable and callback function");
  JSVal itemsArg = a[0];
  JSObject* mo = rt->newObject(0, rt->mapProto);
  auto* m = attachNative<JSMap, NK_MAP>(mo);
  JSVal mv = fromPtr(TAG_OBJ, mo);
  JSVal roots[3] = {itemsArg, cb, mv};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  double i = 0;
  forEachItem(rt, roots[0], [&](JSVal item) {
    JSVal ca[2] = {item, fromNum(i++)};
    JSVal key = rt->call(roots[1], JS_UNDEF, ca, 2);
    if (isNum(key) && asNum(key) == 0.0)
      key = fromNum(0.0);  // normalize -0 to +0
    roots[0] = key;
    int idx = m->findIdx(key);
    JSArray* bucket = nullptr;
    if (idx >= 0 && isTag(m->entries[(size_t)idx].second, TAG_ARR))
      bucket = asPtr<JSArray>(m->entries[(size_t)idx].second);
    else {
      bucket = rt->newArray(0);
      m->set(key, fromPtr(TAG_ARR, bucket));
      JSRuntime::wbObj(mo);
    }
    rt->arrAppend(bucket, item);
  });
  rt->gcTop = gf.prev;
  return mv;
}

JSVal natSetForEach(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* s = asNativeVal<JSSet, NK_SET>(th);
  if (!s)
    rt->throwTypeError("Set.prototype.forEach called on incompatible receiver");
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Set.prototype.forEach callback is not a function");
  JSVal thisArg = n > 1 ? a[1] : JS_UNDEF;
  JSVal roots[3] = {th, cb, thisArg};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  TableCursor at = s->begin();
  for (u32 i; (i = s->next(at)) != ~0u;) {
    JSVal ca[3] = {s->entries[i], s->entries[i], th};
    rt->call(cb, thisArg, ca, 3);
  }
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

// One of the methods that take another set or what has size, has and keys like one
struct SetOp {
  JSRuntime* rt;
  JSSet *s, *other = nullptr, *res = nullptr;  // `other` is a set with the built-in methods, which need no call
  double size;
  enum { THIS, OTHER, RESULT, HAS, KEYS, ITER, NEXT, VAL, N };
  JSVal roots[N];
  GcFrame gf;
  SetOp(JSRuntime* r, JSVal th, const JSVal* a, u32 n, bool makes = false) : rt(r), s(asNativeVal<JSSet, NK_SET>(th)) {
    std::fill_n(roots, +N, JS_UNDEF);
    roots[THIS] = th;
    const JSVal v = roots[OTHER] = n > 0 ? a[0] : JS_UNDEF;
    if (!s)
      rt->throwTypeError("Set method called on incompatible receiver");
    if (!isObjectLike(v))
      rt->throwTypeError("Set operation argument must be an object");
    gf = {rt->gcTop, roots, N};
    rt->gcTop = &gf;
    size = rt->toNumberVal(rt->getProp(v, rt->internProp("size")));
    if (std::isnan(size))
      rt->throwTypeError("The size of the other set is not a number");
    size = std::trunc(size);
    if (size < 0.0)
      rt->throwRangeError("Invalid size of the other set");
    const auto method = [&](const char* name) {
      const JSVal f = rt->getProp(v, rt->internProp(name));
      if (!rt->isCallable(f))
        rt->throwTypeError("The other set has no method " + std::string(name));
      return f;
    };
    roots[HAS] = method("has");
    roots[KEYS] = method("keys");
    if (nativeOf(roots[HAS]) == natSetHas && nativeOf(roots[KEYS]) == natSetValues && hasPlainNext(rt->setIterProto, natSeqIterNext<SIK_SET>, rt->propNext, rt))
      other = asNativeVal<JSSet, NK_SET>(v);
    if (makes) {
      JSObject* const o = rt->newObject(0, rt->setProto);
      res = attachNative<JSSet, NK_SET>(o);
      roots[RESULT] = fromPtr(TAG_OBJ, o);
    }
  }
  SetOp(const SetOp&) = delete;
  bool otherHas(JSVal v) { return other ? other->has(v) : isTruthy(rt->call(roots[HAS], roots[OTHER], &v, 1)); }
  void add(JSVal v) {
    res->add(v);
    JSRuntime::wbObjVal(asPtr<JSObject>(roots[RESULT]), v);
  }
  void copy() {
    for (u32 i = 0; i < s->entLen; i++)
      if (s->alive[i])
        add(s->entries[i]);
  }
  // f(value) for what is in a set until it returns false; calls may change the set
  template <class Fn>
  bool eachOf(JSSet* set, Fn&& f) {
    if (other) {  // no script runs
      for (u32 i = 0; i < set->entLen; i++)
        if (set->alive[i] && !f(set->entries[i]))
          return false;
      return true;
    }
    TableCursor at = set->begin();
    for (u32 i; (i = set->next(at)) != ~0u;)
      if (!f(roots[VAL] = set->entries[i]))
        return false;
    return true;
  }
  void openKeys() {
    if (other)
      return;
    roots[ITER] = rt->call(roots[KEYS], roots[OTHER], nullptr, 0);
    if (!isObjectLike(roots[ITER]))
      rt->throwTypeError("keys() of the other set gave no iterator");
    roots[NEXT] = rt->getProp(roots[ITER], rt->propNext);
  }
  template <class Fn>
  bool eachKey(Fn&& f) {
    if (other)
      return eachOf(other, f);
    while ((roots[VAL] = iterStepValue(rt, roots[ITER], roots[NEXT])) != JS_RET_SENTINEL)
      if (!f(roots[VAL])) {
        rt->closeIterator(roots[ITER], false);
        return false;
      }
    return true;
  }
  JSVal done(JSVal v) {
    rt->gcTop = gf.prev;
    return v;
  }
  JSVal done() { return done(roots[RESULT]); }
};

JSVal natSetUnion(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n, true);
  o.openKeys();
  o.copy();
  o.eachKey([&](JSVal v) { return o.add(v), true; });
  return o.done();
}

JSVal natSetIntersection(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n, true);
  if (o.s->count <= o.size) {
    o.eachOf(o.s, [&](JSVal v) {
      if (o.otherHas(v))
        o.add(v);
      return true;
    });
  } else {
    o.openKeys();
    o.eachKey([&](JSVal v) {
      if (o.s->has(v))
        o.add(v);
      return true;
    });
  }
  return o.done();
}

JSVal natSetDifference(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n, true);
  if (o.other) {
    o.eachOf(o.s, [&](JSVal v) {
      if (!o.other->has(v))
        o.add(v);
      return true;
    });
  } else if (o.s->count <= o.size) {
    o.copy();
    o.eachOf(o.res, [&](JSVal v) {
      if (o.otherHas(v))
        o.res->erase(v);
      return true;
    });
  } else {
    o.copy();
    o.openKeys();
    o.eachKey([&](JSVal v) { return o.res->erase(v), true; });
  }
  return o.done();
}

JSVal natSetSymmetricDifference(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n, true);
  o.openKeys();
  o.copy();
  o.eachKey([&](JSVal v) {
    if (o.s->has(v))
      o.res->erase(v);
    else
      o.add(v);
    return true;
  });
  return o.done();
}

JSVal natSetIsSubsetOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n);
  return o.done(o.s->count <= o.size && o.eachOf(o.s, [&](JSVal v) { return o.otherHas(v); }) ? JS_TRUE : JS_FALSE);
}

JSVal natSetIsSupersetOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n);
  if (o.s->count < o.size)
    return o.done(JS_FALSE);
  o.openKeys();
  return o.done(o.eachKey([&](JSVal v) { return o.s->has(v); }) ? JS_TRUE : JS_FALSE);
}

JSVal natSetIsDisjointFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  SetOp o(rt, th, a, n);
  if (o.s->count <= o.size)
    return o.done(o.eachOf(o.s, [&](JSVal v) { return !o.otherHas(v); }) ? JS_TRUE : JS_FALSE);
  o.openKeys();
  return o.done(o.eachKey([&](JSVal v) { return !o.s->has(v); }) ? JS_TRUE : JS_FALSE);
}

// --- Object.values / Object.entries / Object.fromEntries / Array.from ---

[[gnu::noinline, gnu::cold]] JSVal objectEnumOwnProps(JSRuntime* rt, const JSVal* a, u32 n, bool entries) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSArray* out = rt->newArray(0);
  JSVal roots[6] = {a[0], fromPtr(TAG_ARR, out), JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 6};
  rt->gcTop = &gf;
  auto pushItem = [&](JSVal keyStr, JSVal val) {
    roots[3] = keyStr;
    roots[4] = val;
    if (entries) {
      JSArray* pair = rt->newArray(2);
      roots[5] = fromPtr(TAG_ARR, pair);
      pair->data[0] = roots[3];
      pair->data[1] = roots[4];
      pair->flags |= arrValFlags(roots[3]) | arrValFlags(roots[4]);
      rt->arrAppend(asPtr<JSArray>(roots[1]), roots[5]);
    } else {
      rt->arrAppend(asPtr<JSArray>(roots[1]), roots[4]);
    }
  };
  if (isTag(roots[0], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(roots[0]);
    if (o->flags & OBJ_PROXY) {
      roots[2] = rt->proxyOwnKeys(o);
      if (isTag(roots[2], TAG_ARR)) {
        u32 klen = asPtr<JSArray>(roots[2])->len;
        for (u32 i = 0; i < klen; i++) {
          JSVal kv = asPtr<JSArray>(roots[2])->data[i];
          if (!isTag(kv, TAG_STR))
            continue;
          roots[3] = kv;
          roots[4] = rt->proxyGetOwnPropDesc(asPtr<JSObject>(roots[0]), roots[3]);
          if (!isTag(roots[4], TAG_OBJ) ||
              !isTruthy(rt->getObjProp(asPtr<JSObject>(roots[4]), rt->propEnumerable)))
            continue;
          JSVal pv = rt->proxyGet(asPtr<JSObject>(roots[0]), roots[3], roots[0]);
          pushItem(roots[3], pv);
        }
      }
    } else {
      if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX) {
        JSVal bv = static_cast<JSPrimBox*>(o->nativeData)->val;
        if (isTag(bv, TAG_STR)) {
          JSString* str = asPtr<JSString>(bv);
          u32 slen = rt->strU16Len(str);
          for (u32 i = 0; i < slen; i++) {
            JSVal ks = entries ? fromPtr(TAG_STR, rt->newString(std::to_string(i))) : JS_UNDEF;
            pushItem(ks, rt->getElem(bv, fromNum((double)i)));
          }
        }
      }
      const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(o, true, false));
      rt->arrEnsure(asPtr<JSArray>(roots[1]), asPtr<JSArray>(roots[1])->len + (u32)ord.size());
      for (u32 pid : ord) {
        o = asPtr<JSObject>(roots[0]);
        if (!rt->objHasOwnAny(o, pid) || !rt->isPropEnumerable(o, pid))
          continue;
        JSVal pv = rt->getObjProp(o, pid);
        pushItem(entries ? fromPtr(TAG_STR, rt->propStrs[pid]) : JS_UNDEF, pv);
      }
    }
  } else if (isTag(roots[0], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(roots[0]);
    if (arr->flags & ARR_RE_MATCH)
      rt->materializeReMatchProps(arr);
    const OnFrame<std::vector<u32>> idxs(rt, rt->arrOwnIdxs(arr));
    rt->arrEnsure(asPtr<JSArray>(roots[1]), (u32)idxs.size());
    for (u32 i : idxs) {
      arr = asPtr<JSArray>(roots[0]);
      if (u32 odd; rt->arrOddElem(arr, i, odd) ? !rt->isPropEnumerable(arr->propsObj, odd) : i >= arr->len || rt->isArrHole(arr, i))
        continue;
      JSVal ks = entries ? fromPtr(TAG_STR, rt->newString(std::to_string(i))) : JS_UNDEF;
      pushItem(ks, rt->getElem(roots[0], fromNum((double)i)));
    }
    arr = asPtr<JSArray>(roots[0]);
    if ((arr->flags & ARR_HAS_PROPS) && arr->propsObj) {
      const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(arr->propsObj, true, false));
      for (u32 pid : ord) {
        arr = asPtr<JSArray>(roots[0]);
        JSObject* po = (arr->flags & ARR_HAS_PROPS) ? arr->propsObj : nullptr;
        if (u32 idx; !po || rt->isArrayIndexPid(pid, idx) || !rt->objHasOwnAny(po, pid) || !rt->isPropEnumerable(po, pid))
          continue;
        JSVal pv = rt->getProp(roots[0], pid);
        pushItem(entries ? fromPtr(TAG_STR, rt->propStrs[pid]) : JS_UNDEF, pv);
      }
    }
  } else if (isTag(roots[0], TAG_TYPED)) {
    u32 tlen = asPtr<JSTypedArray>(roots[0])->len;
    rt->arrEnsure(asPtr<JSArray>(roots[1]), tlen);
    for (u32 i = 0; i < tlen; i++) {
      JSVal ks = entries ? fromPtr(TAG_STR, rt->newString(std::to_string(i))) : JS_UNDEF;
      pushItem(ks, rt->getElem(roots[0], fromNum((double)i)));
    }
  } else if (isTag(roots[0], TAG_STR)) {
    JSString* s = asPtr<JSString>(roots[0]);
    u32 slen = rt->strU16Len(s);
    rt->arrEnsure(asPtr<JSArray>(roots[1]), slen);
    for (u32 i = 0; i < slen; i++) {
      JSVal ks = entries ? fromPtr(TAG_STR, rt->newString(std::to_string(i))) : JS_UNDEF;
      pushItem(ks, rt->getElem(roots[0], fromNum((double)i)));
    }
  } else if (isTag(roots[0], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(roots[0]);
    if (cl->props) {
      const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(cl->props, true, false));
      for (u32 pid : ord) {
        cl = asPtr<JSClosure>(roots[0]);
        if (!cl->props || !rt->objHasOwnAny(cl->props, pid) || !rt->isPropEnumerable(cl->props, pid))
          continue;
        JSVal pv = rt->getProp(roots[0], pid);
        pushItem(entries ? fromPtr(TAG_STR, rt->propStrs[pid]) : JS_UNDEF, pv);
      }
    }
  }
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natObjectFromEntries(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal roots[4] = {n > 0 ? a[0] : JS_UNDEF, fromPtr(TAG_OBJ, o), JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  forEachItem(rt, roots[0], [&](JSVal item) {
    if (!isObjectLike(item))
      rt->throwTypeError("Iterator value " + rt->toString(item) + " is not an entry object");
    roots[2] = rt->getElem(item, fromNum(0.0));
    roots[3] = rt->getElem(item, fromNum(1.0));
    createDataProp(*rt, o, rt->propKeyId(roots[2]), roots[3]);
  });
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natObjectGroupBy(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n > 1 ? rt->asFunc(a[1]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("Object.groupBy requires an iterable and callback function");
  JSVal itemsArg = a[0];
  JSObject* o = rt->newObject(0, nullptr);
  o->proto = nullptr;
  JSVal ov = fromPtr(TAG_OBJ, o);
  JSVal roots[3] = {itemsArg, cb, ov};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  double i = 0;
  forEachItem(rt, roots[0], [&](JSVal item) {
    JSVal ca[2] = {item, fromNum(i++)};
    u32 pid = rt->propKeyId(rt->call(roots[1], JS_UNDEF, ca, 2));
    JSVal curB = JS_UNDEF;
    JSArray* bucket = nullptr;
    if (rt->objGetOwn(o, pid, curB) && isTag(curB, TAG_ARR))
      bucket = asPtr<JSArray>(curB);
    else {
      bucket = rt->newArray(0);
      rt->setObjProp(o, pid, fromPtr(TAG_ARR, bucket));
    }
    rt->arrAppend(bucket, item);
  });
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] JSVal natArrayFrom(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSVal src = n > 0 ? a[0] : JS_UNDEF, mapFn = n > 1 ? a[1] : JS_UNDEF, thisArg = n > 2 ? a[2] : JS_UNDEF;
  if (mapFn != JS_UNDEF && !JSRuntime::isCallableTarget(mapFn))
    rt->throwTypeError("Array.from: the mapping function is not callable");
  if (isNullish(src))
    rt->throwNotIterable(src);
  JSVal roots[6] = {src, JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};  // source, result, iterator, next, last
  GcFrame gf{rt->gcTop, roots, 6};
  rt->gcTop = &gf;
  const bool own = isOwnArrayCtor(rt, th);
  uint64_t at = 0;
  auto create = [&](const JSVal* len) { roots[1] = own ? rt->construct(th, len, len ? 1 : 0) : fromPtr(TAG_ARR, rt->newArray(0)); };
  auto add = [&](JSVal v) {
    if (mapFn != JS_UNDEF) {
      JSVal ca[2] = {v, fromNum((double)at)};
      v = rt->call(mapFn, thisArg, ca, 2);
    }
    if (own) {
      roots[5] = v;
      defineElem(rt, roots[1], at, v);
    } else {
      if (at >= kMaxDenseArr)
        rt->throwRangeError("Invalid array length");
      rt->arrAppend(asPtr<JSArray>(roots[1]), v);
    }
    at++;
  };
  auto finish = [&]() {
    if (own)
      rt->setProp(roots[1], rt->propLength, fromNum((double)at), nullptr, true);
    rt->gcTop = gf.prev;
    return roots[1];
  };
  roots[2] = rt->getProp(src, rt->propSymIterator);
  if (isNullish(roots[2])) {
    const uint64_t len = toGenericLen(rt, src);
    const JSVal lenV = fromNum((double)len);
    create(&lenV);
    while (at < len)
      add(rt->getElem(src, fromNum((double)at)));
    return finish();
  }
  if (!JSRuntime::isCallableTarget(roots[2]))
    rt->throwNotIterable(src);
  create(nullptr);
  const JSNativeFn nat = isTag(roots[2], TAG_FUNC) ? asPtr<JSClosure>(roots[2])->native : nullptr;
  if (mapFn == JS_UNDEF && !own && !rt->hasAnyAccessor(rt->propSymIterator) && (nat == natArrIter || nat == natTaIter || nat == natStrIter || nat == natMapIter || nat == natSetIter)) {
    OnFrame<std::vector<JSVal>> items(rt, rt->iterableToVec(src));
    GcFrame gfI{rt->gcTop, items.data(), items.size()};
    rt->gcTop = &gfI;
    for (JSVal v : items)
      add(v);
    return finish();
  }
  forEachItem(rt, src, add, roots[2]);
  return finish();
}

// --- Object Meta-API, Symbol, BigInt, WeakMap/WeakSet, ArrayBuffer/DataView, Proxy/Reflect ---

// ECMA-262 6.2.6.5 ToPropertyDescriptor
void readPropDesc(JSRuntime* rt, JSVal from, PropDesc& d) {
  if (!isObjectLike(from))
    rt->throwTypeError("Property description must be an object: " + briefText(rt, from));
  const auto read = [&](u32 pid, bool& has) {
    has = rt->evalBin(B_IN, fromPtr(TAG_STR, rt->propStrs[pid]), from) == JS_TRUE;
    return has ? rt->getProp(from, pid) : JS_UNDEF;
  };
  d.e = isTruthy(read(rt->propEnumerable, d.hasEnum));
  d.c = isTruthy(read(rt->propConfigurable, d.hasConf));
  d.v[PropDesc::kValue] = read(rt->propValue, d.hasVal);
  d.w = isTruthy(read(rt->propWritable, d.hasW));
  const auto func = [&](const char* name, const char* what, bool& has) {
    const JSVal f = read(rt->internProp(name), has);
    if (f != JS_UNDEF && !rt->isCallable(f))
      rt->throwTypeError(std::string(what) + " must be a function: " + briefText(rt, f));
    return f;
  };
  d.v[PropDesc::kGet] = func("get", "Getter", d.hasGet);
  d.v[PropDesc::kSet] = func("set", "Setter", d.hasSet);
  if ((d.hasGet || d.hasSet) && (d.hasVal || d.hasW))
    rt->throwTypeError("Invalid property descriptor. Cannot both specify accessors and a value or writable attribute, " + briefText(rt, from));
}

// 6.2.6.4 FromPropertyDescriptor
JSVal propDescObject(JSRuntime* rt, const PropDesc& d) {
  JSVal v = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  const auto put = [&](const char* name, bool has, JSVal val) {
    if (has)
      createDataProp(*rt, asPtr<JSObject>(v), rt->internProp(name), val);
  };
  const auto flag = [](bool b) { return b ? JS_TRUE : JS_FALSE; };
  put("value", d.hasVal, d.v[PropDesc::kValue]);
  put("writable", d.hasW, flag(d.w));
  put("get", d.hasGet, d.v[PropDesc::kGet]);
  put("set", d.hasSet, d.v[PropDesc::kSet]);
  put("enumerable", d.hasEnum, flag(d.e));
  put("configurable", d.hasConf, flag(d.c));
  rt->gcTop = gf.prev;
  return v;
}

[[gnu::noinline, gnu::cold]] bool definePropertyCore(JSRuntime* rt, JSVal objVal, JSVal keyVal, JSVal descVal, bool throwOnFail) {
  if (!isObjectLike(objVal)) {
    if (throwOnFail)
      rt->throwTypeError("Object.defineProperty called on non-object");
    return false;
  }
  JSVal roots[3] = {objVal, keyVal, descVal};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  PropDesc desc;
  GcFrame gfDesc{rt->gcTop, desc.v, PropDesc::kValues};
  rt->gcTop = &gfDesc;
  readPropDesc(rt, descVal, desc);
  const bool ok = definePropertyAs(rt, objVal, keyVal, desc, throwOnFail);
  rt->gcTop = gf.prev;
  return ok;
}

// The value of a new length: ECMA-262 ArraySetLength, which converts it twice
JSVal arrayLength(JSRuntime* rt, JSVal v) {
  double d;
  if (isNum(v)) {
    d = asNum(v);
  } else {
    GcFrame gf{rt->gcTop, &v, 1};
    rt->gcTop = &gf;
    const double first = rt->toNumberVal(v);
    d = rt->toNumberVal(v);
    rt->gcTop = gf.prev;
    if ((double)(u32)toInt32(fromNum(first)) != d)
      d = -1;
  }
  if (!(d >= 0.0 && d <= 4294967295.0 && d == std::floor(d)))
    rt->throwRangeError("Invalid array length");
  return fromNum(d + 0.0);
}

[[gnu::noinline, gnu::cold]] bool definePropertyAs(JSRuntime* rt, JSVal objVal, JSVal keyVal, const PropDesc& desc, bool throwOnFail) {
  rt->spreadIfRe(objVal);
  const bool hasGet = desc.hasGet, hasSet = desc.hasSet, hasVal = desc.hasVal, hasW = desc.hasW, hasEnum = desc.hasEnum, hasConf = desc.hasConf;
  const bool isAccDesc = hasGet || hasSet, isDataDesc = hasVal || hasW, dW = desc.w, dE = desc.e, dC = desc.c;
  const JSVal dGet = desc.v[PropDesc::kGet], dSet = desc.v[PropDesc::kSet], dVal = desc.v[PropDesc::kValue];
  if (isTag(objVal, TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(objVal);
    if (!isSym(keyVal)) {
      std::string ks = rt->toString(keyVal);
      if (ks == "length" && !(arr->flags & ARR_HOST_LIST)) {
        JSVal lenV = hasVal ? arrayLength(rt, dVal) : JS_UNDEF;
        const bool fixed = (arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE)) != 0;
        const bool ok = !isAccDesc && !(hasConf && dC) && !(hasEnum && dE) && !(fixed && hasW && dW) &&
                        (!hasVal || asNum(lenV) == (double)arr->len || (!fixed && rt->setPropBool(objVal, rt->propLength, lenV)));
        if (hasW && !dW && !isAccDesc && !(hasConf && dC) && !(hasEnum && dE) && (!fixed || ok))
          arr->flags |= ARR_LEN_NONWRITABLE;
        if (!ok && throwOnFail)
          rt->throwTypeError("Cannot redefine property: length");
        return ok;
      }
      if (u32 ui = 0; rt->isArrayIndexKey(std::string_view(ks), ui)) {
        auto fail = [&](const std::string& why) {
          if (throwOnFail)
            rt->throwTypeError(why);
          return false;
        };
        u32 pid;
        if (arr->flags & ARR_HOST_LIST)
          return fail("Cannot define property " + ks + " of a list");
        if (!rt->arrOddElem(arr, ui, pid)) {
          if (ui >= arr->len || rt->isArrHole(arr, ui)) {
            if (arrDenyExt(arr->flags) || (ui >= arr->len && (arr->flags & ARR_LEN_NONWRITABLE)))
              return fail("Cannot define property " + ks + ", object is not extensible");
            if (!isAccDesc && dW && dE && dC) {
              rt->arrDefineElem(arr, ui, dVal);
              return true;
            }
          } else {
            const bool w = !(arr->flags & ARR_FROZEN), c = !(arr->flags & (ARR_FROZEN | ARR_SEALED));
            if (!c && (isAccDesc || dC || (hasEnum && !dE) || (!w && (dW || (hasVal && !sameValEq(rt, dVal, rt->arrGetAt(arr, ui)))))))
              return fail("Cannot redefine property: " + ks);
            if (!isAccDesc && (!hasW || dW == w) && (!hasEnum || dE) && (!hasConf || dC == c)) {
              if (hasVal && w)
                rt->arrDefineElem(arr, ui, dVal);
              return true;
            }
          }
          JSVal roots[5] = {objVal, keyVal, dGet, dSet, dVal};
          GcFrame gf{rt->gcTop, roots, 5};
          rt->gcTop = &gf;
          rt->arrMakeOdd(arr, ui);
          rt->gcTop = gf.prev;
        }
        return definePropertyAs(rt, fromPtr(TAG_OBJ, arr->propsObj), keyVal, desc, throwOnFail);
      }
    }
    return definePropertyAs(rt, fromPtr(TAG_OBJ, rt->arrNamedProps(arr)), keyVal, desc, throwOnFail);
  }
  if (isTag(objVal, TAG_TYPED)) {
    if (!isSym(keyVal)) {
      double idx = 0;
      if (isNum(keyVal))
        idx = asNum(keyVal) + 0.0;  // the key of -0 is "0"
      if (isNum(keyVal) || rt->isCanonicalNumericIndex(rt->toString(keyVal), idx)) {
        const bool isIndex = idx >= 0 && idx < (double)asPtr<JSTypedArray>(objVal)->len && std::floor(idx) == idx;
        if (!isIndex || isAccDesc || (hasConf && !dC) || (hasEnum && !dE) || (hasW && !dW)) {
          if (throwOnFail)
            rt->throwTypeError(isIndex ? "Cannot redefine property: " + rt->toString(keyVal) : "Invalid typed array index");
          return false;
        }
        if (hasVal)
          rt->setElem(objVal, fromNum(idx), dVal);
        return true;
      }
    }
    JSObject* props = rt->typedNamedProps(asPtr<JSTypedArray>(objVal));
    return definePropertyAs(rt, fromPtr(TAG_OBJ, props), keyVal, desc, throwOnFail);
  }
  JSObject* o = nullptr;
  if (isTag(objVal, TAG_OBJ)) {
    o = asPtr<JSObject>(objVal);
    if (o->flags & OBJ_PROXY) {
      JSVal r[2] = {isSym(keyVal) ? keyVal : fromPtr(TAG_STR, rt->newString(rt->toString(keyVal))), JS_UNDEF};
      GcFrame gf{rt->gcTop, r, 2};
      rt->gcTop = &gf;
      r[1] = propDescObject(rt, desc);
      const u32 scope = JSRuntime::scopeOfGlobalObj(o);
      const bool ok = scope != ~0u ? rt->globalDefine(scope, r[0], r[1], throwOnFail) : rt->proxyDefineProperty(o, r[0], r[1]);
      rt->gcTop = gf.prev;
      if (!ok && throwOnFail)
        rt->throwTypeError("Proxy 'defineProperty' trap returned falsy");
      return ok;
    }
  } else {
    JSClosure* cl = asPtr<JSClosure>(objVal);
    if (!cl->props) {
      cl->props = rt->newObject(0, rt->funcProtoFor(cl));
      JSRuntime::wbClosure(cl);
    }
    o = cl->props;
  }
  u32 pid = rt->propKeyId(keyVal);
  if (__builtin_expect((o->flags & OBJ_CONST_FOLDED) && rt->isPropConstFolded(pid), 0))
    rt->noteConstObjMut(o, pid);
  rt->materializeMeta(o, pid);
  if (isTag(objVal, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(objVal);
    bool ownAcc = rt->objHasOwnAcc(o, pid);
    if (!ownAcc && !rt->objHasOwn(o, pid)) {
      if (pid == rt->propPrototype && JSRuntime::funcHasLazyProto(cl)) {
        rt->ensureFuncProto(cl);
        o = cl->props;
      } else if (rt->isFuncBuiltin(cl, pid)) {
        rt->defineFuncProp(o, pid, rt->funcBuiltin(cl, pid));
      }
    }
  }
  if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX && rt->isBoxedUnit(o, pid)) {
    const bool same = !isAccDesc && !(hasConf && dC) && !(hasEnum && !dE) && !(hasW && dW) &&
                      (!hasVal || sameValEq(rt, dVal, rt->getObjProp(o, pid)));
    if (!same && throwOnFail)
      rt->throwTypeError("Cannot redefine property: " + rt->propNames[pid]);
    return same;
  }
  // ECMA-262 10.4.4.2: an element of `arguments` that stays writable stays the same as the parameter
  if (Upval* cell = rt->unmapArg(o, pid)) {
    JSVal root = fromPtr(TAG_UPVAL, cell);
    GcFrame gf{rt->gcTop, &root, 1};
    rt->gcTop = &gf;
    const bool ok = definePropertyAs(rt, objVal, keyVal, desc, false);
    rt->gcTop = gf.prev;
    if (!ok || (!isAccDesc && !(hasW && !dW)))
      static_cast<JSMappedArgs*>(o->nativeData)->cells[(size_t)strToNum(rt->propNames[pid])] = cell;
    if (ok && hasVal) {  // also when it becomes read-only
      cell->val = dVal;
      rt->wbUpvalVal(cell, dVal);
    }
    if (!ok && throwOnFail)
      rt->throwTypeError("Cannot redefine property: " + rt->propNames[pid]);
    return ok;
  }
  bool curIsAcc = rt->objHasOwnAcc(o, pid);
  bool curIsData = !curIsAcc && rt->objHasOwn(o, pid);
  bool exists = curIsAcc || curIsData;
  if (!exists) {
    if (o->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)) {
      if (throwOnFail)
        rt->throwTypeError("Cannot define property " + rt->propNames[pid] + ", object is not extensible");
      return false;
    }
    PropMeta pm{hasW ? dW : false, hasEnum ? dE : false, hasConf ? dC : false};
    if (isAccDesc) {
      rt->defineAccessor(o, pid, dGet, false);
      rt->defineAccessor(o, pid, dSet, true);
    } else {
      u32 savedFlags = o->flags & (OBJ_HAS_META | OBJ_FROZEN | OBJ_EXOTIC_PROTO);
      JSObject* savedProto = o->proto;
      o->flags &= ~(OBJ_HAS_META | OBJ_FROZEN | OBJ_EXOTIC_PROTO);
      o->proto = nullptr;
      rt->setObjProp(o, pid, dVal);
      o->proto = savedProto;
      o->flags |= savedFlags;
    }
    if (isAccDesc || !pm.writable || !pm.enumerable || !pm.configurable)
      rt->setPropMeta(o, pid, pm);
    if (!pm.writable)
      rt->markPidRO(pid);
    if (pid == rt->propSymHasInstance)
      rt->customHasInstance = true;
    if (pid == rt->propSymSpecies)
      rt->customSpecies = true;
    if (pid == rt->propCall)
      rt->anyFuncOwnCall = true;
    if (pid == rt->propApply) {
      rt->anyFuncOwnApply = true;
      rt->bumpProtoEpochProp(rt->propApply);
    }
    rt->bumpObjMetaEpochObj(o);
    if (o->flags & OBJ_PROTO) {
      rt->bumpProtoEpochProp(pid);
      rt->shapeGuardEpoch++;
      rt->noteProtoPropWrite(o, pid);
    }
    return true;
  }
  // Existing property: ES262 §10.1.6.3 ValidateAndApplyPropertyDescriptor
  PropMeta curPm{true, true, true};
  if ((o->flags & (OBJ_HAS_META | OBJ_KEPT_META)) && rt->propMeta.count(o) && rt->propMeta[o].count(pid))
    curPm = rt->propMeta[o][pid];
  if (o->flags & OBJ_FROZEN) {
    curPm.writable = false;
    curPm.configurable = false;
  } else if (o->flags & OBJ_SEALED) {
    curPm.configurable = false;
  }
  auto fail = [&]() -> bool {
    if (throwOnFail)
      rt->throwTypeError("Cannot redefine property: " + rt->propNames[pid]);
    return false;
  };
  if (!curPm.configurable) {
    if (hasConf && dC)
      return fail();
    if (hasEnum && dE != curPm.enumerable)
      return fail();
    if (isAccDesc && !curIsAcc)
      return fail();
    if (isDataDesc && !curIsData)
      return fail();
    if (curIsData) {
      JSVal curVal = JS_UNDEF;
      rt->objGetOwn(o, pid, curVal);
      if (!curPm.writable) {
        if (hasW && dW)
          return fail();
        if (hasVal && !sameValEq(rt, dVal, curVal))
          return fail();
      }
    } else if (curIsAcc) {
      Accessor& curAcc = rt->accessors[o][pid];
      if (hasGet && !sameValEq(rt, dGet, curAcc.getter))
        return fail();
      if (hasSet && !sameValEq(rt, dSet, curAcc.setter))
        return fail();
    }
  }
  PropMeta pm = curPm;
  if (hasEnum)
    pm.enumerable = dE;
  if (hasConf)
    pm.configurable = dC;
  if (isAccDesc) {
    if (curIsData) {
      rt->defineAccessor(o, pid, hasGet ? dGet : JS_UNDEF, false);
      rt->defineAccessor(o, pid, hasSet ? dSet : JS_UNDEF, true);
    } else {
      if (hasGet)
        rt->defineAccessor(o, pid, dGet, false);
      if (hasSet)
        rt->defineAccessor(o, pid, dSet, true);
    }
  } else if (isDataDesc) {
    if (curIsAcc) {
      rt->accessors[o].erase(pid);
      pm.writable = hasW ? dW : false;
      JSObject* savedProto = o->proto;
      u32 savedFlags = o->flags & (OBJ_HAS_META | OBJ_FROZEN | OBJ_EXOTIC_PROTO);
      o->proto = nullptr;
      o->flags &= ~(OBJ_HAS_META | OBJ_FROZEN | OBJ_EXOTIC_PROTO);
      rt->setObjProp(o, pid, hasVal ? dVal : JS_UNDEF);
      o->proto = savedProto;
      o->flags |= savedFlags;
    } else {
      if (hasW)
        pm.writable = dW;
      if (hasVal) {
        JSObject* savedProto = o->proto;
        u32 savedFlags = o->flags & (OBJ_HAS_META | OBJ_FROZEN | OBJ_EXOTIC_PROTO);
        o->proto = nullptr;
        o->flags &= ~(OBJ_HAS_META | OBJ_FROZEN | OBJ_EXOTIC_PROTO);
        rt->setObjProp(o, pid, dVal);
        o->proto = savedProto;
        o->flags |= savedFlags;
      }
    }
  }
  rt->setPropMeta(o, pid, pm);
  if (!pm.writable)
    rt->markPidRO(pid);
  if (pid == rt->propSymHasInstance)
    rt->customHasInstance = true;
  if (pid == rt->propSymSpecies)
    rt->customSpecies = true;
  rt->bumpObjMetaEpochObj(o);
  if (o->flags & OBJ_PROTO) {
    rt->bumpProtoEpochProp(pid);
    rt->shapeGuardEpoch++;
    rt->noteProtoPropWrite(o, pid);
  }
  return true;
}

// ECMA-262 20.1.2.3.1 ObjectDefineProperties: all descriptors are read before the first property is defined
void defineFromProps(JSRuntime* rt, JSVal obj, JSVal props) {
  if (isNullish(props))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSVal roots[5] = {obj, isObjectLike(props) ? props : rt->boxPrimitive(props), JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  roots[2] = objectOwnKeys(rt, roots[1]);
  JSArray* keys = asPtr<JSArray>(roots[2]);
  roots[3] = fromPtr(TAG_ARR, rt->newArray());
  JSArray* vals = asPtr<JSArray>(roots[3]);
  OnFrame<std::vector<std::pair<u32, PropDesc>>> descs(rt);
  for (u32 i = 0; i < keys->len; i++) {
    const JSVal at[2] = {roots[1], rt->arrGetAt(keys, i)};
    roots[4] = natObjectGetOwnPropDesc(rt, JS_UNDEF, at, 2);
    if (!isObjectLike(roots[4]) || !isTruthy(rt->getProp(roots[4], rt->propEnumerable)))
      continue;
    roots[4] = rt->getElem(roots[1], keys->data[i]);
    PropDesc d;
    GcFrame gfDesc{rt->gcTop, d.v, PropDesc::kValues};
    rt->gcTop = &gfDesc;
    readPropDesc(rt, roots[4], d);
    for (const JSVal v : d.v)
      rt->arrAppend(vals, v);
    rt->gcTop = gfDesc.prev;
    descs.push_back({i, d});
  }
  for (const auto& [i, d] : descs)
    definePropertyAs(rt, roots[0], keys->data[i], d, true);
  rt->gcTop = gf.prev;
}

JSVal makeDataDesc(JSRuntime* rt, JSVal val, bool w, bool e, bool c) {
  return rt->newShaped(rt->dataDescShapeId, {val, w ? JS_TRUE : JS_FALSE, e ? JS_TRUE : JS_FALSE, c ? JS_TRUE : JS_FALSE});
}

[[gnu::noinline, gnu::cold]] JSVal natObjectGetOwnPropDesc(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  if (n < 2)
    return JS_UNDEF;
  if (isObjectLike(a[1])) {
    JSVal r[2] = {a[0], JS_UNDEF};
    GcFrame gf{rt->gcTop, r, 2};
    rt->gcTop = &gf;
    r[1] = toPropKey(rt, a[1]);
    const JSVal d = natObjectGetOwnPropDesc(rt, JS_UNDEF, r, 2);
    rt->gcTop = gf.prev;
    return d;
  }
  if (isTag(a[0], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(a[0]);
    if (arr->flags & ARR_RE_MATCH)
      rt->materializeReMatchProps(arr);
    if (arr->flags & ARR_HAS_PROPS) {
      if (arr->propsObj) {
        JSVal na[2] = {fromPtr(TAG_OBJ, arr->propsObj), a[1]};
        JSVal d = natObjectGetOwnPropDesc(rt, JS_UNDEF, na, 2);
        if (d != JS_UNDEF)
          return d;
      }
    }
    if (!isSym(a[1])) {
      std::string ks = rt->toString(a[1]);
      const bool host = arr->flags & ARR_HOST_LIST;
      if (ks == "length" && !host)
        return makeDataDesc(rt, fromNum((double)arr->len), !(arr->flags & (ARR_FROZEN | ARR_LEN_NONWRITABLE)), false, false);
      double d = strToNum(ks);
      int64_t ii = (int64_t)d;
      if (ii >= 0 && (double)ii == d && std::to_string(ii) == ks && (uint64_t)ii < arr->len && !rt->isArrHole(arr, (u32)ii))
        return makeDataDesc(rt, rt->arrGetAt(arr, (u32)ii), !(arr->flags & ARR_FROZEN), true, host || !(arr->flags & (ARR_FROZEN | ARR_SEALED)));
    }
    return JS_UNDEF;
  }
  if (isTag(a[0], TAG_STR)) {
    JSString* s = asPtr<JSString>(a[0]);
    if (!isSym(a[1])) {
      std::string ks = rt->toString(a[1]);
      u32 slen = rt->strU16Len(s);
      if (ks == "length")
        return makeDataDesc(rt, fromNum((double)slen), false, false, false);
      double d = strToNum(ks);
      int64_t ii = (int64_t)d;
      if (ii >= 0 && (double)ii == d && std::to_string(ii) == ks && (uint64_t)ii < slen)
        return makeDataDesc(rt, rt->getElem(a[0], fromNum((double)ii)), false, true, false);
    }
    return JS_UNDEF;
  }
  if (isTag(a[0], TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(a[0]);
    if (!isSym(a[1])) {
      std::string ks = rt->toString(a[1]);
      double d = strToNum(ks);
      int64_t ii = (int64_t)d;
      if (ii >= 0 && (double)ii == d && std::to_string(ii) == ks && (uint64_t)ii < t->len)
        return makeDataDesc(rt, rt->getElem(a[0], fromNum((double)ii)), true, true, true);
    }
    if (t->namedProps) {
      JSVal args[] = {fromPtr(TAG_OBJ, t->namedProps), a[1]};
      return natObjectGetOwnPropDesc(rt, JS_UNDEF, args, 2);
    }
    return JS_UNDEF;
  }
  if (isTag(a[0], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(a[0]);
    u32 pid = rt->propKeyId(a[1]);
    if (cl->props && (rt->objHasOwn(cl->props, pid) ||
                      rt->objHasOwnAcc(cl->props, pid))) {
      JSVal na[2] = {fromPtr(TAG_OBJ, cl->props), a[1]};
      return natObjectGetOwnPropDesc(rt, JS_UNDEF, na, 2);
    }
    if (rt->isFuncBuiltin(cl, pid))
      return makeDataDesc(rt, rt->getProp(a[0], pid), false, false, true);
    if (pid == rt->propPrototype && JSRuntime::funcHasLazyProto(cl))
      return makeDataDesc(rt, rt->getProp(a[0], pid), true, false, false);
    return JS_UNDEF;
  }
  if (!isTag(a[0], TAG_OBJ))
    return JS_UNDEF;
  JSObject* o = asPtr<JSObject>(a[0]);
  if (o->flags & OBJ_PROXY)
    return rt->proxyGetOwnPropDesc(o, isSym(a[1]) ? a[1] : fromPtr(TAG_STR, rt->newString(rt->toString(a[1]))));
  rt->spreadIfRe(a[0]);
  if ((o->flags & OBJ_NATIVE) && o->nativeKind == NK_PRIM_BOX) {
    JSVal bv = static_cast<JSPrimBox*>(o->nativeData)->val;
    if (isTag(bv, TAG_STR) && !isSym(a[1])) {
      std::string ks = rt->toString(a[1]);
      JSString* s = asPtr<JSString>(bv);
      u32 slen = rt->strU16Len(s);
      if (ks == "length")
        return makeDataDesc(rt, fromNum((double)slen), false, false, false);
      double d = strToNum(ks);
      int64_t ii = (int64_t)d;
      if (ii >= 0 && (double)ii == d && std::to_string(ii) == ks && (uint64_t)ii < slen)
        return makeDataDesc(rt, rt->getElem(bv, fromNum((double)ii)), false, true, false);
    }
  }
  u32 pid = rt->propKeyId(a[1]);
  JSVal ownVal = JS_UNDEF;
  bool isData = rt->objGetOwn(o, pid, ownVal);
  bool isAcc = rt->objHasOwnAcc(o, pid);
  if (!isData && !isAcc)
    return JS_UNDEF;
  PropMeta pm;
  if (o->flags & OBJ_ARGS_META)
    pm = rt->argsDefaultMeta(o, pid);
  else if ((o->flags & OBJ_CTOR_META) && pid == rt->propConstructor)
    pm.enumerable = false;
  else if ((o->flags & (OBJ_HAS_META | OBJ_KEPT_META)) && rt->propMeta.count(o) && rt->propMeta[o].count(pid))
    pm = rt->propMeta[o][pid];
  if (o->flags & OBJ_FROZEN) {
    pm.writable = false;
    pm.configurable = false;
  } else if (o->flags & OBJ_SEALED) {
    pm.configurable = false;
  }
  if (!isAcc)
    return makeDataDesc(rt, ownVal, pm.writable, pm.enumerable, pm.configurable);
  const Accessor& acc = rt->accessors[o][pid];
  return rt->newShaped(rt->accDescShapeId, {acc.getter, acc.setter, pm.enumerable ? JS_TRUE : JS_FALSE, pm.configurable ? JS_TRUE : JS_FALSE});
}

JSVal natObjectGetOwnPropSyms(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSArray* out = rt->newArray(0);
  JSVal roots[3] = {a[0], fromPtr(TAG_ARR, out), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  auto pushSyms = [&](JSObject* o) {
    if (o->flags & OBJ_PROXY) {
      roots[2] = rt->proxyOwnKeys(o);
      if (isTag(roots[2], TAG_ARR)) {
        u32 klen = asPtr<JSArray>(roots[2])->len;
        for (u32 i = 0; i < klen; i++) {
          JSVal kv = asPtr<JSArray>(roots[2])->data[i];
          if (isSym(kv))
            rt->arrAppend(asPtr<JSArray>(roots[1]), kv);
        }
      }
      return;
    }
    for (u32 pid : rt->objAllOwnKeys(o, false, true))
      rt->arrAppend(asPtr<JSArray>(roots[1]), fromSym(rt->propSymId[pid]));
  };
  if (isTag(roots[0], TAG_OBJ)) {
    pushSyms(asPtr<JSObject>(roots[0]));
  } else if (isTag(roots[0], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(roots[0]);
    if (cl->props)
      pushSyms(cl->props);
  } else if (isTag(roots[0], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(roots[0]);
    if ((arr->flags & ARR_HAS_PROPS) && arr->propsObj)
      pushSyms(arr->propsObj);
  } else if (isTag(roots[0], TAG_TYPED)) {
    if (JSObject* po = asPtr<JSTypedArray>(roots[0])->namedProps)
      pushSyms(po);
  }
  rt->gcTop = gf.prev;
  return roots[1];
}

// ECMA-262 [[OwnPropertyKeys]]: indices, names, symbols
JSVal objectOwnKeys(JSRuntime* rt, JSVal v) {
  if (isTag(v, TAG_OBJ) && (asPtr<JSObject>(v)->flags & OBJ_PROXY))
    return rt->proxyOwnKeys(asPtr<JSObject>(v));
  JSVal roots[2] = {v, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  roots[1] = objectOwnStringKeys(rt, roots, 1, false);
  JSArray* syms = asPtr<JSArray>(natObjectGetOwnPropSyms(rt, JS_UNDEF, roots, 1));
  for (u32 i = 0; i < syms->len; i++)
    rt->arrAppend(asPtr<JSArray>(roots[1]), rt->arrGetAt(syms, i));
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natObjectGetOwnPropDescs(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || isNullish(a[0]))
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSObject* out = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, out);
  JSVal roots[4] = {a[0], ov, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[2] = objectOwnKeys(rt, roots[0]);
  for (u32 i = 0; i < asPtr<JSArray>(roots[2])->len; i++) {
    JSVal da[2] = {roots[0], rt->arrGetAt(asPtr<JSArray>(roots[2]), i)};
    roots[3] = natObjectGetOwnPropDesc(rt, JS_UNDEF, da, 2);
    if (roots[3] != JS_UNDEF)
      js_def_accessor_dyn(rt, roots[1], da[1], roots[3], 3);
  }
  rt->gcTop = gf.prev;
  return ov;
}

// ECMA-262 7.3.14 SetIntegrityLevel, of a proxy that is not extensible any more
[[gnu::noinline, gnu::cold]] void restrictProxy(JSRuntime* rt, JSVal proxy, bool frozen) {
  JSVal roots[2] = {proxy, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  roots[1] = rt->proxyOwnKeys(asPtr<JSObject>(proxy));
  PropDesc d;
  d.hasConf = true;
  for (u32 i = 0; i < asPtr<JSArray>(roots[1])->len; i++) {
    const JSVal own[2] = {proxy, rt->arrGetAt(asPtr<JSArray>(roots[1]), i)};
    if (frozen) {
      const JSVal now = natObjectGetOwnPropDesc(rt, JS_UNDEF, own, 2);
      if (now == JS_UNDEF)
        continue;
      d.hasW = rt->objHasOwn(asPtr<JSObject>(now), rt->propValue);
    }
    definePropertyAs(rt, proxy, own[1], d, true);
  }
  rt->gcTop = gf.prev;
}

// 7.3.15 TestIntegrityLevel
[[gnu::noinline, gnu::cold]] bool isProxyRestricted(JSRuntime* rt, JSVal proxy, bool frozen) {
  if (rt->proxyIsExtensible(asPtr<JSObject>(proxy)))
    return false;
  JSVal keys = rt->proxyOwnKeys(asPtr<JSObject>(proxy));
  GcFrame gf{rt->gcTop, &keys, 1};
  rt->gcTop = &gf;
  bool all = true;
  for (u32 i = 0; all && i < asPtr<JSArray>(keys)->len; i++) {
    const JSVal own[2] = {proxy, rt->arrGetAt(asPtr<JSArray>(keys), i)};
    const JSVal now = natObjectGetOwnPropDesc(rt, JS_UNDEF, own, 2);
    const auto is = [&](const char* name) {
      JSVal v = JS_UNDEF;
      return rt->objGetOwn(asPtr<JSObject>(now), rt->internProp(name), v) && v == JS_TRUE;
    };
    all = now == JS_UNDEF || !(is("configurable") || (frozen && is("writable")));
  }
  rt->gcTop = gf.prev;
  return all;
}

JSVal objRestrictImpl(JSRuntime* rt, const JSVal* a, u32 n, u32 objFl, u32 arrFl, const char* proxyErr) {
  if (n == 0)
    return JS_UNDEF;
  if (isTag(a[0], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(a[0]);
    if (o->flags & OBJ_PROXY) {
      if (!rt->proxyPreventExtensions(o))
        rt->throwTypeError(proxyErr);
      if (objFl != OBJ_NONEXT)
        restrictProxy(rt, a[0], objFl & OBJ_FROZEN);
      return a[0];
    }
    rt->spreadIfRe(fromPtr(TAG_OBJ, o));
    if ((objFl & OBJ_FROZEN) && (o->flags & OBJ_NATIVE) && o->nativeKind == NK_ARGS)
      for (size_t i = 0; i < static_cast<JSMappedArgs*>(o->nativeData)->cells.size(); i++)
        rt->unmapArg(o, rt->internProp(std::to_string(i)));
    rt->setObjSlowFlags(o, objFl);
    if (objFl & OBJ_FROZEN) {
      rt->anyFrozenObj = true;
      rt->invalidateMegaSetTrans();
    }
    rt->bumpObjMetaEpochObj(o);
    if (o->flags & OBJ_PROTO) {
      rt->bumpProtoEpochAll();
      rt->shapeGuardEpoch++;
    }
  } else if (isTag(a[0], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(a[0]);
    if ((arr->flags & ARR_HOST_LIST) && (arrFl & ARR_SEALED) && arr->len)
      rt->throwTypeError("Cannot redefine the elements of a list");
    if (arr->flags & ARR_RE_MATCH)
      rt->materializeReMatchProps(arr);
    if (arrFl & ARR_FROZEN)
      rt->arrClearObjMono(arr);
    arr->flags |= arrFl;
    if ((arr->flags & ARR_HAS_PROPS) && arr->propsObj)
      rt->setObjSlowFlags(arr->propsObj, objFl);
  } else if (isTag(a[0], TAG_FUNC) || isTag(a[0], TAG_TYPED)) {
    JSObject* o;
    if (isTag(a[0], TAG_TYPED)) {
      JSTypedArray* t = asPtr<JSTypedArray>(a[0]);
      if (!taFixedLength(t))
        rt->throwTypeError("Cannot prevent the extension of a typed array on a resizable ArrayBuffer");
      o = rt->typedNamedProps(t);
      if (objFl != OBJ_NONEXT && t->len) {
        rt->setObjSlowFlags(o, OBJ_NONEXT);
        rt->throwTypeError(objFl & OBJ_FROZEN ? "Cannot freeze array buffer views with elements"
                                              : "Cannot seal array buffer views with elements");
      }
    } else {
      JSClosure* cl = asPtr<JSClosure>(a[0]);
      o = objFl == OBJ_NONEXT ? rt->funcProps(cl) : rt->ownFuncProps(cl);
      // Compiled code may store without a look at the flags
      rt->bumpObjMetaEpochObj(o);
      rt->shapeGuardEpoch++;
    }
    rt->setObjSlowFlags(o, objFl);
    if (objFl & OBJ_FROZEN) {
      rt->anyFrozenObj = true;
      rt->invalidateMegaSetTrans();
    }
  }
  return a[0];
}

JSVal objIsRestrictedImpl(JSRuntime* rt, const JSVal* a, u32 n, bool frozen) {
  if (n == 0)
    return JS_TRUE;
  if (isTag(a[0], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(a[0]);
    if (o->flags & OBJ_PROXY)
      return isProxyRestricted(rt, a[0], frozen) ? JS_TRUE : JS_FALSE;
    if (o->flags & (frozen ? OBJ_FROZEN : (OBJ_SEALED | OBJ_FROZEN)))
      return JS_TRUE;
    if (!(o->flags & (frozen ? (OBJ_SEALED | OBJ_NONEXT) : OBJ_NONEXT)))
      return JS_FALSE;
    for (u32 pid : rt->objOwnKeys(o))
      if (rt->propIsSym[pid] < 2 && (rt->isPropConfigurable(o, pid) || (frozen && rt->isPropWritable(o, pid))))
        return JS_FALSE;
    if (o->flags & OBJ_HAS_ACC) {
      auto ait = rt->accessors.find(o);
      if (ait != rt->accessors.end())
        for (const auto& kv : ait->second)
          if (rt->propIsSym[kv.first] < 2 && rt->isPropConfigurable(o, kv.first))
            return JS_FALSE;
    }
    return JS_TRUE;
  }
  if (isTag(a[0], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(a[0]);
    if (!cl->props || !(cl->props->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)) || !(cl->flags & CL_OWN_PROPS))
      return JS_FALSE;
    const JSVal props = fromPtr(TAG_OBJ, cl->props);
    return objIsRestrictedImpl(rt, &props, 1, frozen);
  }
  if (isTag(a[0], TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(a[0]);
    if (!t->namedProps || t->len)
      return JS_FALSE;
    const JSVal props = fromPtr(TAG_OBJ, t->namedProps);
    return objIsRestrictedImpl(rt, &props, 1, frozen);
  }
  if (isTag(a[0], TAG_ARR) && (asPtr<JSArray>(a[0])->flags & (ARR_HOST_LIST | ARR_SEALED)) == ARR_HOST_LIST)
    return JS_FALSE;
  if (isTag(a[0], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(a[0]);
    if ((arr->flags & (frozen ? ARR_FROZEN : ARR_SEALED | ARR_FROZEN)) || (arr->flags & ARR_HOST_LIST))
      return JS_TRUE;
    if (!arrDenyExt(arr->flags) || (frozen && !(arr->flags & ARR_LEN_NONWRITABLE)))
      return JS_FALSE;
    for (u32 i : rt->arrOwnIdxs(arr))
      if (u32 pid; !rt->arrOddElem(arr, i, pid))
        return JS_FALSE;
    if (!(arr->flags & ARR_HAS_PROPS) || !arr->propsObj)
      return JS_TRUE;
    const JSVal props = fromPtr(TAG_OBJ, arr->propsObj);
    return objIsRestrictedImpl(rt, &props, 1, frozen);
  }
  return isObjectLike(a[0]) ? JS_FALSE : JS_TRUE;
}

JSVal natObjectIsExtensible(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_FALSE;
  if (isTag(a[0], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(a[0]);
    if (o->flags & OBJ_PROXY)
      return rt->proxyIsExtensible(o) ? JS_TRUE : JS_FALSE;
    return (o->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)) ? JS_FALSE : JS_TRUE;
  }
  if (isTag(a[0], TAG_ARR))
    return arrDenyExt(asPtr<JSArray>(a[0])->flags) ? JS_FALSE : JS_TRUE;
  if (isTag(a[0], TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(a[0]);
    return (cl->props && (cl->props->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT))) ? JS_FALSE : JS_TRUE;
  }
  if (isTag(a[0], TAG_TYPED)) {
    const JSObject* o = asPtr<JSTypedArray>(a[0])->namedProps;
    return (o && (o->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT))) ? JS_FALSE : JS_TRUE;
  }
  return isObjectLike(a[0]) ? JS_TRUE : JS_FALSE;
}

// --- Global structuredClone(val) with Cycle Preservation ---

// Another SharedArrayBuffer of the memory of `of`, which stays alive with it
JSObject* newBufferOfSameMemory(JSRuntime* rt, JSObject* of) {
  auto* from = asNative<JSArrayBuffer, NK_ARRAYBUFFER>(of);
  JSObject* o = rt->newObject(0, rt->sabProto);
  auto* ab = attachNative<JSArrayBuffer, NK_ARRAYBUFFER>(
      o, JSArrayBuffer{from->data, from->byteLen, true, from->maxByteLen, from->resizable, false, true});
  ab->owner = from->owner ? from->owner : of;
  ObjSlabPool::writeBarrier(o);
  if (from->resizable) {
    if (from->hostLength) {
      ab->hostResize = from->hostResize;
      ab->hostLength = from->hostLength;
    } else {
      ab->hostResize = [rt, from](u32 to) { rt->setBufferLength(*from, to); return true; };
      ab->hostLength = [from] { return from->byteLen; };
    }
    ab->hostSized = &rt->hostSized;
    rt->hostSized.push_back(ab);
  }
  return o;
}

JSVal structuredCloneRec(JSRuntime* rt, JSVal v, std::unordered_map<JSVal, JSVal>& seen) {
  rt->checkStack();
  if (isNum(v) || v == JS_UNDEF || v == JS_NULL || v == JS_TRUE || v == JS_FALSE || isBigInt(v) || isTag(v, TAG_STR))
    return v;
  if (isSym(v) || isTag(v, TAG_FUNC) || (isTag(v, TAG_ARR) && (asPtr<JSArray>(v)->flags & ARR_HOST_LIST)))
    rt->throwVal(rt->newErrorObj("DataCloneError", "Value could not be cloned"));
  if (auto it = seen.find(v); it != seen.end())
    return it->second;
  auto keepRoot = [&](JSVal r) {
    if (rt->vtop >= rt->vstack.size())
      rt->vstack.resize(rt->vstack.size() * 2, JS_UNDEF);
    rt->vstack[rt->vtop++] = r;
  };
  if (isTag(v, TAG_ARR)) {
    JSArray* src = asPtr<JSArray>(v);
    // A getter of an element may change src
    const u32 len = src->len, dEnd = std::min(len, src->cap);
    JSArray* dst = rt->newArrayOfLen(len, src);
    if (src->flags & ARR_SPARSE)
      rt->arrSetHoles(dst, len);
    JSVal dv = fromPtr(TAG_ARR, dst);
    seen[v] = dv;
    keepRoot(dv);
    std::vector<u32> far;
    if (auto it = rt->arrSparse.find(src); it != rt->arrSparse.end())
      for (const auto& kv : it->second)
        far.push_back(kv.first);
    for (u32 i : rt->arrOddIdxs(src))
      if (i >= dEnd)
        far.push_back(i);
    std::sort(far.begin(), far.end());
    auto clone = [&](u32 i) {
      if (u32 pid; rt->arrOddElem(src, i, pid)) {
        if (rt->isPropEnumerable(src->propsObj, pid))
          rt->arrSetAt(dst, i, structuredCloneRec(rt, rt->getElem(v, fromNum((double)i)), seen));
      } else if (i < src->len && !rt->isArrHole(src, i))
        rt->arrSetAt(dst, i, structuredCloneRec(rt, rt->arrGetAt(src, i), seen));
    };
    for (u32 i = 0; i < dEnd; i++)
      clone(i);
    for (u32 i : far)
      clone(i);
    if ((src->flags & ARR_HAS_PROPS) && src->propsObj)
      for (u32 pid : rt->objAllOwnKeys(src->propsObj, true, false))
        if (u32 i; !rt->isArrayIndexPid(pid, i) && rt->objHasOwnAny(src->propsObj, pid) && rt->isPropEnumerable(src->propsObj, pid))
          rt->setObjProp(rt->arrNamedProps(dst), pid, structuredCloneRec(rt, rt->getProp(v, pid), seen));
    return dv;
  }
  if (isTag(v, TAG_TYPED)) {
    JSTypedArray* src = asPtr<JSTypedArray>(v);
    if (src->flags & TA_OOB)
      rt->throwVal(makeDomError(rt, "DataCloneError", "Cannot clone a typed array of a detached or too short ArrayBuffer"));
    JSObject* srcBuf = rt->getTypedBuffer(src);
    JSVal clonedBufV = structuredCloneRec(rt, fromPtr(TAG_OBJ, srcBuf), seen);
    JSTypedArray* dst = rt->newTypedFromBuffer(src->kind, asPtr<JSObject>(clonedBufV), src->byteOffset, src->len, (src->flags & TA_TRACKS) != 0);
    JSVal dv = fromPtr(TAG_TYPED, dst);
    seen[v] = dv;
    keepRoot(dv);
    return dv;
  }
  if (isTag(v, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(v);
    if (o->flags & OBJ_NATIVE) {
      switch ((NativeKind)o->nativeKind) {
      case NK_DATE: {
        auto* sd = static_cast<JSDate*>(o->nativeData);
        JSObject* d = rt->newObject(0, rt->dateProto);
        attachNative<JSDate, NK_DATE>(d, JSDate{sd->ms});
        JSVal dv = fromPtr(TAG_OBJ, d);
        seen[v] = dv;
        keepRoot(dv);
        return dv;
      }
      case NK_REGEXP: {
        auto* sr = static_cast<JSRegExp*>(o->nativeData);
        JSVal dv = makeRegExpObj(rt, sr->patStr(), sr->flagsStr());
        seen[v] = dv;
        keepRoot(dv);
        return dv;
      }
      case NK_ARRAYBUFFER: {
        auto* sab = static_cast<JSArrayBuffer*>(o->nativeData);
        if (sab->detached)
          rt->throwVal(makeDomError(rt, "DataCloneError", "Cannot clone a detached ArrayBuffer"));
        if (sab->shared) {
          JSVal dv = fromPtr(TAG_OBJ, newBufferOfSameMemory(rt, o));
          seen[v] = dv;
          keepRoot(dv);
          return dv;
        }
        JSObject* dab = rt->newArrayBuffer(sab->byteLen, false, sab->resizable, sab->maxByteLen);
        if (sab->byteLen)
          memcpy(asNative<JSArrayBuffer, NK_ARRAYBUFFER>(dab)->data, sab->data, sab->byteLen);
        JSVal dv = fromPtr(TAG_OBJ, dab);
        seen[v] = dv;
        keepRoot(dv);
        return dv;
      }
      case NK_DATAVIEW: {
        auto* sdv = static_cast<JSDataView*>(o->nativeData);
        if (sdv->oob)
          rt->throwVal(makeDomError(rt, "DataCloneError", "Cannot clone a DataView of a detached or too short ArrayBuffer"));
        JSVal clonedBufV = structuredCloneRec(rt, fromPtr(TAG_OBJ, sdv->bufferObj), seen);
        JSObject* d = rt->newDataView(asPtr<JSObject>(clonedBufV), sdv->byteOffset, sdv->byteLen, sdv->tracks);
        JSVal dv = fromPtr(TAG_OBJ, d);
        seen[v] = dv;
        keepRoot(dv);
        return dv;
      }
      case NK_MAP: {
        auto* sm = static_cast<JSMap*>(o->nativeData);
        JSObject* d = rt->newObject(0, rt->mapProto);
        auto* dm = attachNative<JSMap, NK_MAP>(d);
        JSVal dv = fromPtr(TAG_OBJ, d);
        seen[v] = dv;
        keepRoot(dv);
        for (u32 i = 0; i < sm->entLen; i++)
          if (sm->alive[i]) {
            JSVal ck = structuredCloneRec(rt, sm->entries[i].first, seen);
            JSVal cv = structuredCloneRec(rt, sm->entries[i].second, seen);
            dm->set(ck, cv);
            JSRuntime::wbObj(d);
          }
        return dv;
      }
      case NK_SET: {
        auto* ss = static_cast<JSSet*>(o->nativeData);
        JSObject* d = rt->newObject(0, rt->setProto);
        auto* ds = attachNative<JSSet, NK_SET>(d);
        JSVal dv = fromPtr(TAG_OBJ, d);
        seen[v] = dv;
        keepRoot(dv);
        for (u32 i = 0; i < ss->entLen; i++)
          if (ss->alive[i]) {
            ds->add(structuredCloneRec(rt, ss->entries[i], seen));
            JSRuntime::wbObj(d);
          }
        return dv;
      }
      default:
        rt->throwVal(rt->newErrorObj("DataCloneError", "Object could not be cloned"));
      }
    }
    if (o->flags & OBJ_ERROR) {
      bool dom = false;
      for (JSObject* p = o->proto; p && !dom; p = p->proto)
        dom = p == rt->domExceptionProto;
      const JSVal nv = rt->getProp(v, rt->propName);
      const std::string name = nv == JS_UNDEF ? "Error" : rt->toString(nv);
      JSObject* d = rt->newObject(0, dom ? rt->domExceptionProto : name == "DOMException" ? rt->errorProto
                                                                                          : rt->errorProtoFor(name.c_str()));
      d->flags |= OBJ_ERROR;
      const JSVal dv = seen[v] = fromPtr(TAG_OBJ, d);
      keepRoot(v);
      keepRoot(dv);
      if (dom)
        rt->setHiddenProp(d, rt->propName, fromPtr(TAG_STR, rt->newString(name)));
      for (u32 pid : {rt->propMessage, rt->propStack, rt->propCause, rt->internProp(dom ? "code" : "errors")})
        if (rt->objHasOwn(o, pid))
          rt->setHiddenProp(d, pid, structuredCloneRec(rt, rt->getObjProp(o, pid), seen));
      return dv;
    }
    JSObject* d = rt->newObject(0, rt->objProto);
    JSVal dv = fromPtr(TAG_OBJ, d);
    seen[v] = dv;
    keepRoot(v);
    keepRoot(dv);
    const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(o, true, false));
    for (u32 pid : ord) {
      if (!rt->objHasOwnAny(o, pid) || !rt->isPropEnumerable(o, pid))
        continue;
      JSVal pv = rt->getObjProp(o, pid);
      keepRoot(pv);
      js_def_accessor(rt, dv, pid, structuredCloneRec(rt, pv, seen), 3);
    }
    return dv;
  }
  return v;
}

JSVal natStructuredClone(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_UNDEF;
  const size_t savedTop = rt->vtop;
  OnFrame<std::unordered_map<JSVal, JSVal>> seen(rt);
  const JSVal list = n > 1 && !isNullish(a[1]) ? rt->getProp(a[1], rt->internProp("transfer")) : JS_UNDEF;
  OnFrame<std::vector<JSVal>> moved(rt);
  auto keepRoot = [&](JSVal v) {
    if (rt->vtop >= rt->vstack.size())
      rt->vstack.resize(rt->vstack.size() * 2, JS_UNDEF);
    rt->vstack[rt->vtop++] = v;
  };
  if (list != JS_UNDEF)
    static_cast<std::vector<JSVal>&>(moved) = rt->iterableToVec(list);
  for (const JSVal v : moved)
    keepRoot(v);
  OnFrame<std::vector<JSVal>> made(rt);
  // Until the copy is complete both objects have the memory and only the old one owns it
  for (const JSVal v : moved) {
    auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v);
    if (!ab || ab->shared || ab->external || ab->detached || seen.count(v))
      rt->throwVal(makeDomError(rt, "DataCloneError", "A value in the transfer list could not be transferred"));
    JSObject* o = rt->newObject(0, rt->abProto);
    attachNative<JSArrayBuffer, NK_ARRAYBUFFER>(o, JSArrayBuffer{ab->data, ab->byteLen, false, ab->maxByteLen, ab->resizable, false, true});
    made.push_back(fromPtr(TAG_OBJ, o));
    keepRoot(made.back());
    seen[v] = made.back();
  }
  const JSVal res = structuredCloneRec(rt, a[0], seen);
  for (const JSVal v : moved)
    if (asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v)->detached) {
      for (const JSVal m : made)
        rt->detachArrayBuffer(asPtr<JSObject>(m));
      rt->throwVal(makeDomError(rt, "DataCloneError", "An ArrayBuffer in the transfer list is detached"));
    }
  for (size_t i = 0; i < moved.size(); i++) {
    auto* from = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(moved[i]);
    auto* to = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(made[i]);
    to->external = false;
    if (to->byteLen != from->byteLen)
      rt->setBufferLength(*to, from->byteLen);
    rt->detachArrayBuffer(asPtr<JSObject>(moved[i]));
  }
  rt->vtop = savedTop;
  return res;
}

bool setProtoCore(JSRuntime* rt, JSVal objVal, JSVal protoVal, bool throwOnFail) {
  const JSVal made = objVal;  // below, a function is the object with its properties
  if (protoVal != JS_NULL && !isObjectLike(protoVal))
    rt->throwTypeError("Object prototype may only be an Object or null");
  auto hasCycle = [&](JSVal target, JSVal cand) -> bool {
    while (isObjectLike(cand)) {
      if (cand == target)
        return true;
      if (isTag(cand, TAG_OBJ) && (asPtr<JSObject>(cand)->flags & OBJ_PROXY))
        return false;
      cand = rt->getProtoVal(cand);
    }
    return false;
  };
  if (isTag(objVal, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(objVal);
    if (rt->arrProtoValFor(a) == protoVal)
      return true;
    if (arrDenyExt(a->flags)) {
      if (throwOnFail)
        rt->throwTypeError("Cannot set prototype of non-extensible object");
      return false;
    }
    if (hasCycle(objVal, protoVal)) {
      if (throwOnFail)
        rt->throwTypeError("Cyclic __proto__ value");
      return false;
    }
    JSVal held[2] = {objVal, protoVal};
    GcFrame gf{rt->gcTop, held, 2};
    rt->gcTop = &gf;
    rt->setArrProto(a, protoVal);
    rt->gcTop = gf.prev;
    rt->markProtoValChain(protoVal);
    if (rt->listIsProto)
      rt->bumpProtoEpochAll();
    return true;
  }
  if (isTag(objVal, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(objVal);
    if (rt->taProtoValFor(t) == protoVal)
      return true;
    if (hasCycle(objVal, protoVal)) {
      if (throwOnFail)
        rt->throwTypeError("Cyclic __proto__ value");
      return false;
    }
    t->flags |= TA_CUSTOM_PROTO;
    rt->setExoticProto(t, protoVal);
    if (isHeapVal(protoVal))
      rt->dirtyTAs.push_back(t);
    rt->markProtoValChain(protoVal);
    if (rt->listIsProto)
      rt->bumpProtoEpochAll();
    return true;
  }
  if (isTag(objVal, TAG_FUNC)) {
    JSClosure* cl = asPtr<JSClosure>(objVal);
    if (rt->getProtoVal(objVal) == protoVal)
      return true;
    if (cl->props && (cl->props->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT))) {
      if (throwOnFail)
        rt->throwTypeError("Cannot set prototype of non-extensible object");
      return false;
    }
    if (hasCycle(objVal, protoVal)) {
      if (throwOnFail)
        rt->throwTypeError("Cyclic __proto__ value");
      return false;
    }
    if (!cl->props) {
      cl->props = rt->newObject(0, rt->funcProtoFor(cl));
      JSRuntime::wbClosure(cl);
    }
    rt->dropPlainCtor(cl);
    if (isTag(protoVal, TAG_FUNC)) {
      cl->superCtor = protoVal;
      JSRuntime::wbClosure(cl);
      JSClosure* pcl = asPtr<JSClosure>(protoVal);
      if (!pcl->props) {
        pcl->props = rt->newObject(0, rt->funcProtoFor(pcl));
        JSRuntime::wbClosure(pcl);
      }
      JSObject* po = cl->props;
      if (po->flags & OBJ_EXOTIC_PROTO) {
        po->flags &= ~OBJ_EXOTIC_PROTO;
        rt->eraseExoticProto(po);
      }
      po->proto = pcl->props;
      JSRuntime::wbObj(po);
      rt->noteShapeProto(po->shapeId, po->proto);
      rt->markProtoChain(po->proto);
      // Code that relies on this function, not on its shape, has marked the object with its properties
      if ((po->flags & (OBJ_PROTO | OBJ_CONST_FOLDED)) || rt->anyFuncOwnApply)
        rt->bumpProtoEpochAll();
      return true;
    }
    cl->superCtor = JS_UNDEF;
    objVal = fromPtr(TAG_OBJ, cl->props);
  }
  if (!isTag(objVal, TAG_OBJ))
    return true;
  JSObject* o = asPtr<JSObject>(objVal);
  if (o->flags & OBJ_PROXY) {
    bool ok = rt->proxySetProtoOf(o, protoVal);
    if (!ok && throwOnFail)
      rt->throwTypeError("Proxy 'setPrototypeOf' trap returned falsy");
    return ok;
  }
  JSVal curP = (o->flags & OBJ_EXOTIC_PROTO)
                   ? (rt->exoticProtos.count(o) ? rt->exoticProtos[o] : JS_NULL)
                   : (o->proto ? fromPtr(TAG_OBJ, o->proto) : JS_NULL);
  if (curP == protoVal)
    return true;
  if (o->flags & (OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT)) {
    if (throwOnFail)
      rt->throwTypeError("Cannot set prototype of non-extensible object");
    return false;
  }
  if (hasCycle(objVal, protoVal)) {
    if (throwOnFail)
      rt->throwTypeError("Cyclic __proto__ value");
    return false;
  }
  const bool plainProto = isTag(protoVal, TAG_OBJ) && !(asPtr<JSObject>(protoVal)->flags & OBJ_PROXY);
  if (isTag(made, TAG_OBJ) && (plainProto || protoVal == JS_NULL) && rt->moveShapeToProto(o, plainProto ? asPtr<JSObject>(protoVal) : nullptr)) {
    rt->markProtoChain(o->proto);
    return true;
  }
  if (plainProto) {
    if (o->flags & OBJ_EXOTIC_PROTO) {
      o->flags &= ~OBJ_EXOTIC_PROTO;
      rt->eraseExoticProto(o);
    }
    o->proto = asPtr<JSObject>(protoVal);
    JSRuntime::wbObj(o);
    rt->noteShapeProto(o->shapeId, o->proto);
    rt->markProtoChain(o->proto);
  } else if (protoVal == JS_NULL) {
    if (o->flags & OBJ_EXOTIC_PROTO) {
      o->flags &= ~OBJ_EXOTIC_PROTO;
      rt->eraseExoticProto(o);
    }
    o->proto = nullptr;
    rt->noteShapeProto(o->shapeId, nullptr);
  } else {
    o->proto = nullptr;
    rt->noteShapeProto(o->shapeId, nullptr);
    rt->setObjSlowFlags(o, OBJ_EXOTIC_PROTO);
    ObjSlabPool::markSlow(o);
    rt->setExoticProto(o, protoVal);
    JSRuntime::wbObjVal(o, protoVal);
    rt->markProtoValChain(protoVal);
  }
  if (__builtin_expect(o->flags & OBJ_CONST_FOLDED, 0))
    rt->noteConstObjMut(o);
  if (rt->isIntrinsic(o, &JSIntrinsics::arrProto) || rt->isIntrinsic(o, &JSIntrinsics::objProto))
    rt->arrProtoHasElem = 1;
  rt->bumpProtoEpochAll();
  rt->shapeGuardEpoch++;
  return true;
}

// --- BigInt Builtins ---

JSVal natBigIntWrapImpl(JSRuntime* rt, const JSVal* a, u32 n, bool isSigned) {
  double bd = n > 0 ? rt->toNumberVal(a[0]) : 0.0;
  bd = std::isnan(bd) ? 0.0 : std::trunc(bd);
  if (bd < 0.0 || !std::isfinite(bd) || bd > 9007199254740991.0)
    rt->throwRangeError("Invalid bits");
  uint64_t bits = (uint64_t)bd;
  VmBigInt x = bigFromVal(rt->toBigIntValue(n > 1 ? a[1] : JS_UNDEF));
  if (bits == 0)
    return JS_BIGINT_ZERO;
  if (x.isZero() || ((!x.neg || isSigned) && bits > (uint64_t)x.d.size() * 32ULL))
    return rt->newBigInt(x);
  if (bits > 1048576ULL)
    rt->throwRangeError("Maximum BigInt size exceeded");
  size_t nL = (size_t)((bits + 31) / 32);
  u32 tb = (u32)(bits % 32);
  uint32_t tm = tb ? ((1u << tb) - 1u) : ~0u;
  std::vector<uint32_t> u(nL, 0);
  for (size_t i = 0; i < std::min(x.d.size(), nL); i++)
    u[i] = x.d[i];
  u[nL - 1] &= tm;
  auto tc = [&](std::vector<uint32_t>& m) {
    uint64_t c = 1;
    for (size_t i = 0; i < nL; i++) {
      uint64_t v = (uint64_t)(~m[i]) + c;
      m[i] = (uint32_t)v;
      c = v >> 32;
    }
    m[nL - 1] &= tm;
  };
  if (x.neg) {
    bool any = false;
    for (uint32_t w : u)
      any |= (w != 0);
    if (any)
      tc(u);
  }
  VmBigInt res;
  if (isSigned) {
    uint32_t sb = tb ? (1u << (tb - 1)) : 0x80000000u;
    if (u[nL - 1] & sb) {
      tc(u);
      res.neg = true;
    }
  }
  res.d = std::move(u);
  res.norm();
  return rt->newBigInt(res);
}

JSVal JSRuntime::toBigIntValue(JSVal v) {
  if (isObjectLike(v))
    v = toPrimitive(v, "number");
  if (isBigInt(v))
    return v;
  if (v == JS_TRUE || v == JS_FALSE)
    return newBigInt(VmBigInt::fromI64(v == JS_TRUE));
  if (!isTag(v, TAG_STR))
    throwTypeError((isSym(v) ? std::string("Cannot convert symbol") : "Cannot convert " + toString(v)) + " to a BigInt");
  bool ok = false;
  const VmBigInt b = strToBigInt(strView(asPtr<JSString>(v)), &ok);
  if (!ok)
    throwSyntaxError("Cannot convert " + toString(v) + " to a BigInt");
  return newBigInt(b);
}

JSVal natBigIntCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->markHasBigInt();
  if (n == 0)
    rt->throwTypeError("Cannot convert undefined to a BigInt");
  JSVal v = a[0];
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "number");
  if (isBigInt(v))
    return v;
  if (v == JS_TRUE)
    return rt->newBigInt(VmBigInt::fromI64(1));
  if (v == JS_FALSE)
    return JS_BIGINT_ZERO;
  if (isNum(v)) {
    double d = asNum(v);
    if (!std::isfinite(d) || std::trunc(d) != d)
      rt->throwRangeError("The number cannot be converted to a BigInt because it is not an integer");
    if (d == 0.0)
      return JS_BIGINT_ZERO;
    bool neg = d < 0;
    double ad = std::fabs(d);
    int exp = 0;
    double mant = std::frexp(ad, &exp);
    uint64_t m53 = (uint64_t)std::ldexp(mant, 53);
    VmBigInt bn = VmBigInt::fromU64(m53);
    if (exp > 53)
      bn = VmBigInt::shl(bn, (uint64_t)(exp - 53));
    else if (exp < 53)
      bn = VmBigInt::shr(bn, (uint64_t)(53 - exp));
    bn.neg = neg;
    bn.norm();
    return rt->newBigInt(bn);
  }
  if (isTag(v, TAG_STR)) {
    bool ok = false;
    VmBigInt bn = strToBigInt(strView(asPtr<JSString>(v)), &ok);
    if (!ok)
      rt->throwSyntaxError("Cannot convert string to a BigInt");
    return rt->newBigInt(bn);
  }
  rt->throwTypeError("Cannot convert value to a BigInt");
}

JSVal natBigIntToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal pv = unwrapPrimBox(th);
  if (!isBigInt(pv))
    rt->throwTypeError("BigInt.prototype.toString requires that 'this' be a BigInt");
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
  return fromPtr(TAG_STR, rt->newString(bigFromVal(pv).toStr(radix)));
}

[[gnu::noinline, gnu::cold]] JSVal natBigIntToLocaleString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal pv = unwrapPrimBox(th);
  if (!isBigInt(pv))
    rt->throwTypeError("BigInt.prototype.toLocaleString requires that 'this' be a BigInt");
  return intlToLocaleString(rt, intlDecimal(rt, pv), a, n);
}

// --- WeakMap & WeakSet Builtins ---

[[gnu::noinline, gnu::cold]] JSVal natWeakMapCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->maybeGC();
  JSObject* o = rt->newObject(0, rt->weakMapProto);
  attachNative<JSWeakMap, NK_WEAKMAP>(o);
  rt->liveWeakMaps.push_back(o);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (n && !isNullish(a[0]))
    fillCollection(rt, ov, a[0]);
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] JSVal natWeakMapGetOrInsert(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = asNativeVal<JSWeakMap, NK_WEAKMAP>(th);
  if (!wm)
    rt->throwTypeError("WeakMap.prototype.getOrInsert called on non-WeakMap");
  JSVal k = n > 0 ? a[0] : JS_UNDEF;
  if (!canBeHeldWeakly(rt, k))
    rt->throwTypeError("Invalid value used as weak map key");
  auto it = wm->entries.find(k);
  if (it != wm->entries.end())
    return it->second;
  JSVal v = n > 1 ? a[1] : JS_UNDEF;
  wm->entries[k] = v;
  return v;
}

[[gnu::noinline, gnu::cold]] JSVal natWeakMapGetOrInsertComputed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* wm = asNativeVal<JSWeakMap, NK_WEAKMAP>(th);
  if (!wm)
    rt->throwTypeError("WeakMap.prototype.getOrInsertComputed called on non-WeakMap");
  const JSVal cb = n > 1 ? rt->asFunc(a[1]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("WeakMap.prototype.getOrInsertComputed requires a callback function");
  JSVal k = a[0];
  if (!canBeHeldWeakly(rt, k))
    rt->throwTypeError("Invalid value used as weak map key");
  auto it = wm->entries.find(k);
  if (it != wm->entries.end())
    return it->second;
  JSVal roots[3] = {th, k, cb};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSVal v = rt->call(roots[2], JS_UNDEF, &roots[1], 1);
  wm->entries[roots[1]] = v;
  rt->gcTop = gf.prev;
  return v;
}

JSVal natWeakSetCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->maybeGC();
  JSObject* o = rt->newObject(0, rt->weakSetProto);
  attachNative<JSWeakSet, NK_WEAKSET>(o);
  rt->liveWeakSets.push_back(o);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (n && !isNullish(a[0]))
    fillCollection(rt, ov, a[0]);
  rt->gcTop = gf.prev;
  return ov;
}

// --- WeakRef & FinalizationRegistry Builtins ---

JSVal natFinRegRegister(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* fr = asNativeVal<JSFinalizationReg, NK_FINALIZATION_REG>(th);
  if (!fr)
    rt->throwTypeError("FinalizationRegistry.prototype.register called on incompatible receiver");
  JSVal target = n > 0 ? a[0] : JS_UNDEF;
  JSVal held = n > 1 ? a[1] : JS_UNDEF;
  JSVal token = n > 2 ? a[2] : JS_UNDEF;
  if (!canBeHeldWeakly(rt, target))
    rt->throwTypeError("FinalizationRegistry.prototype.register: invalid target");
  if (target == held)
    rt->throwTypeError("FinalizationRegistry.prototype.register: target and heldValue must not be the same");
  bool hasTok = (token != JS_UNDEF);
  if (hasTok && !canBeHeldWeakly(rt, token))
    rt->throwTypeError("FinalizationRegistry.prototype.register: invalid unregister token");
  fr->add({target, held, token, hasTok});
  JSRuntime::wbObj(asPtr<JSObject>(th));
  return JS_UNDEF;
}

// --- ArrayBuffer & DataView Builtins (with ES2024 Resizable/Growable & transfer) ---

[[gnu::noinline, gnu::cold]] JSVal natAbResizable(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || ab->shared)
    rt->throwTypeError("Not an ArrayBuffer");
  return ab->resizable ? JS_TRUE : JS_FALSE;
}

[[gnu::noinline, gnu::cold]] JSVal natAbDetached(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || ab->shared)
    rt->throwTypeError("Not an ArrayBuffer");
  return ab->detached ? JS_TRUE : JS_FALSE;
}

[[gnu::noinline, gnu::cold]] JSVal natAbResize(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || ab->shared)
    rt->throwTypeError("Not an ArrayBuffer");
  if (!ab->resizable)
    rt->throwTypeError("ArrayBuffer is not resizable");
  const double nd = toIndexNum(rt, n > 0 ? a[0] : JS_UNDEF, "Invalid newByteLength for ArrayBuffer.prototype.resize");  // may run code
  if (ab->detached)
    rt->throwTypeError("Cannot resize a detached ArrayBuffer");
  if (nd > (double)ab->maxByteLen)
    rt->throwRangeError("Invalid newByteLength for ArrayBuffer.prototype.resize");
  const u32 nl = (u32)nd;
  if (ab->hostResize) {
    if (!ab->hostResize(nl))
      rt->throwRangeError("ArrayBuffer.prototype.resize: the memory cannot have this length");
    return JS_UNDEF;
  }
  if (nl < ab->byteLen)
    memset(ab->data + nl, 0, ab->byteLen - nl);
  rt->setBufferLength(*ab, nl);
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal abTransferImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool toFixed) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || ab->shared)
    rt->throwTypeError("Not an ArrayBuffer");
  const double want = n > 0 && a[0] != JS_UNDEF ? std::trunc(rt->toNumberVal(a[0])) : ab->byteLen;  // may run code
  if (want < 0 || want > 9007199254740991.0)
    rt->throwRangeError("Invalid array buffer length");
  if (ab->detached)
    rt->throwTypeError("Cannot transfer a detached ArrayBuffer");
  if (ab->external)
    rt->throwTypeError("Cannot transfer an external ArrayBuffer");
  const bool resizable = !toFixed && ab->resizable;
  if (want > (resizable ? ab->maxByteLen : UINT32_MAX))
    rt->throwRangeError("Invalid newByteLength for ArrayBuffer transfer");
  return fromPtr(TAG_OBJ, rt->moveArrayBuffer(asPtr<JSObject>(th), std::isnan(want) ? 0u : (u32)want, resizable, ab->maxByteLen));
}

[[gnu::noinline, gnu::cold]] JSVal natAbTransfer(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return abTransferImpl(rt, th, a, n, false);
}

[[gnu::noinline, gnu::cold]] JSVal natAbTransferToFixedLength(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return abTransferImpl(rt, th, a, n, true);
}

[[gnu::noinline, gnu::cold]] JSVal natSabGrowable(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || !ab->shared)
    rt->throwTypeError("Not a SharedArrayBuffer");
  return ab->resizable ? JS_TRUE : JS_FALSE;
}

[[gnu::noinline, gnu::cold]] JSVal natSabGrow(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(th);
  if (!ab || !ab->shared)
    rt->throwTypeError("Not a SharedArrayBuffer");
  if (!ab->resizable)
    rt->throwTypeError("SharedArrayBuffer is not growable");
  const double nd = toIndexNum(rt, n > 0 ? a[0] : JS_UNDEF, "Invalid newByteLength for SharedArrayBuffer.prototype.grow");
  rt->syncHostLengths();
  if (nd < (double)ab->byteLen || nd > (double)ab->maxByteLen)
    rt->throwRangeError("Invalid newByteLength for SharedArrayBuffer.prototype.grow");
  if (ab->hostResize) {  // alone finds out what other threads do
    if (!ab->hostResize((u32)nd))
      rt->throwRangeError("SharedArrayBuffer.prototype.grow: the memory cannot have this length");
  } else
    rt->setBufferLength(*ab, (u32)nd);
  rt->syncHostLengths();
  return JS_UNDEF;
}

// --- Atomics (backed by C11/__atomic_* sequential-consistency ops) ---

JSVal runAtomicsOp(JSRuntime* rt, AtomicOpKind op, const JSVal* a, u32 n) {
  JSTypedArray* t = atomicsArray(rt, n ? a[0] : JS_UNDEF);
  if (t->kind == TA_F32 || t->kind == TA_F64 || t->kind == TA_F16 || t->kind == TA_U8C)
    rt->throwTypeError("Atomics requires an integer TypedArray");
  const size_t idx = atomicsIndex(rt, t, n > 1 ? a[1] : JS_UNDEF);
  bool isBig = (t->kind == TA_I64 || t->kind == TA_U64);
  uint64_t uv = 0, urep = 0;
  JSVal stored = n > 2 ? a[2] : JS_UNDEF;  // the result of store() is the value before it is cut to the element
  if (op != AT_LOAD) {
    JSVal vArg = stored;
    if (isBig) {
      stored = rt->toBigIntValue(vArg);
      uv = (uint64_t)bigFromVal(stored).toI64();
    } else {
      const double d = rt->toNumberVal(vArg);
      uv = (uint64_t)(int64_t)toInt32(fromNum(d));
      stored = fromNum(std::isnan(d) ? 0.0 : std::trunc(d) + 0.0);
    }
  }
  if (op == AT_CMPXCHG) {
    JSVal rArg = n > 3 ? a[3] : JS_UNDEF;
    if (isBig)
      urep = (uint64_t)bigFromVal(rt->toBigIntValue(rArg)).toI64();
    else
      urep = (uint64_t)(int64_t)toInt32(fromNum(rt->toNumberVal(rArg)));
  }
  atomicsAgain(rt, t, idx);
  JSVal res = JS_UNDEF;
  switch (t->kind) {
  case TA_I8: res = fromNum((double)execAtomicPrim<int8_t>((int8_t*)t->data + idx, op, (int8_t)uv, (int8_t)urep)); break;
  case TA_U8: res = fromNum((double)execAtomicPrim<uint8_t>((uint8_t*)t->data + idx, op, (uint8_t)uv, (uint8_t)urep)); break;
  case TA_I16: res = fromNum((double)execAtomicPrim<int16_t>((int16_t*)t->data + idx, op, (int16_t)uv, (int16_t)urep)); break;
  case TA_U16: res = fromNum((double)execAtomicPrim<uint16_t>((uint16_t*)t->data + idx, op, (uint16_t)uv, (uint16_t)urep)); break;
  case TA_I32: res = fromNum((double)execAtomicPrim<int32_t>((int32_t*)t->data + idx, op, (int32_t)uv, (int32_t)urep)); break;
  case TA_U32: res = fromNum((double)execAtomicPrim<uint32_t>((uint32_t*)t->data + idx, op, (uint32_t)uv, (uint32_t)urep)); break;
  case TA_I64: res = rt->newBigInt(VmBigInt::fromI64(execAtomicPrim<int64_t>((int64_t*)t->data + idx, op, (int64_t)uv, (int64_t)urep))); break;
  case TA_U64: res = rt->newBigInt(VmBigInt::fromU64(execAtomicPrim<uint64_t>((uint64_t*)t->data + idx, op, uv, urep))); break;
  default: break;
  }
  return op == AT_STORE ? stored : res;
}

[[gnu::noinline, gnu::cold]] const void* validateAtomicsWaitTarget(JSRuntime* rt, const JSVal* a, u32 n,
                                                                          bool requireShared, JSTypedArray*& outTa,
                                                                          size_t& outIdx, bool& isShared) {
  JSTypedArray* t = atomicsArray(rt, n ? a[0] : JS_UNDEF);
  if (t->kind != TA_I32 && t->kind != TA_I64)
    rt->throwTypeError("Atomics.wait/notify requires an Int32Array or BigInt64Array");
  auto* ab = t->bufferObj ? asNative<JSArrayBuffer, NK_ARRAYBUFFER>(t->bufferObj) : nullptr;
  isShared = (ab && ab->shared);
  if (requireShared && !isShared)
    rt->throwTypeError("Atomics.wait/waitAsync requires a SharedArrayBuffer");
  outTa = t;
  outIdx = atomicsIndex(rt, t, n > 1 ? a[1] : JS_UNDEF);
  atomicsAgain(rt, t, outIdx);
  return (const uint8_t*)t->data + outIdx * taElemSize(t->kind);
}

[[gnu::noinline, gnu::cold]] bool atomicsMatchesExpected(JSRuntime* rt, JSTypedArray* t, size_t idx,
                                                                JSVal expVal) {
  if (t->kind == TA_I64) {
    int64_t exp = bigFromVal(rt->toBigIntValue(expVal)).toI64();
    atomicsAgain(rt, t, idx);
    int64_t cur = __atomic_load_n((int64_t*)t->data + idx, __ATOMIC_SEQ_CST);
    return cur == exp;
  }
  int32_t exp = toInt32(fromNum(rt->toNumberVal(expVal)));
  atomicsAgain(rt, t, idx);
  int32_t cur = __atomic_load_n((int32_t*)t->data + idx, __ATOMIC_SEQ_CST);
  return cur == exp;
}

[[gnu::noinline, gnu::cold]] JSVal natAtomicsWait(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSTypedArray* t = nullptr;
  size_t idx = 0;
  bool isShared = false;
  const void* addr = validateAtomicsWaitTarget(rt, a, n, true, t, idx, isShared);
  JSVal expVal = n > 2 ? a[2] : JS_UNDEF;
  int64_t exp64 = 0;
  int32_t exp32 = 0;
  if (t->kind == TA_I64) {
    exp64 = bigFromVal(rt->toBigIntValue(expVal)).toI64();
  } else {
    exp32 = toInt32(fromNum(rt->toNumberVal(expVal)));
  }
  double timeout = INFINITY;
  if (n > 3 && a[3] != JS_UNDEF) {
    double tv = rt->toNumberVal(a[3]);
    timeout = std::isnan(tv) ? INFINITY : std::max(0.0, tv);
  }
  atomicsAgain(rt, t, idx);
  addr = (const uint8_t*)t->data + idx * taElemSize(t->kind);
#ifdef RIVR_JS_WASM
  int64_t timeoutNs = -1;
  if (std::isfinite(timeout)) {
    const double ns = timeout * 1e6;
    timeoutNs = ns >= (double)INT64_MAX ? INT64_MAX : (int64_t)ns;
  }
  auto pollStop = [](void* d) -> bool {
    auto* r = static_cast<JSRuntime*>(d);
    return r->pastDeadline();
  };
  int32_t rc = (t->kind == TA_I64)
      ? rivr_wasm::globalAtomicWait64(addr, exp64, timeoutNs, pollStop, rt)
      : rivr_wasm::globalAtomicWait32(addr, exp32, timeoutNs, pollStop, rt);
  if (rc == -2) {
    rt->execTimedOut = true;
    rt->throwRangeError("Script execution timed out");
  }
  if (rc == 0)
    return fromPtr(TAG_STR, rt->newString("ok"));
  if (rc == 1)
    return fromPtr(TAG_STR, rt->newString("not-equal"));
  return fromPtr(TAG_STR, rt->newString("timed-out"));
#else
  bool eq = (t->kind == TA_I64)
      ? (__atomic_load_n((int64_t*)t->data + idx, __ATOMIC_SEQ_CST) == exp64)
      : (__atomic_load_n((int32_t*)t->data + idx, __ATOMIC_SEQ_CST) == exp32);
  if (!eq)
    return fromPtr(TAG_STR, rt->newString("not-equal"));
  if (timeout > 0.0 && std::isfinite(timeout)) {
    double waitMs = std::min(timeout, 5000.0);
    std::this_thread::sleep_for(std::chrono::microseconds((int64_t)(waitMs * 1000.0)));
  }
  return fromPtr(TAG_STR, rt->newString("timed-out"));
#endif
}

bool JSRuntime::hasReadyAtomicWaiters() const {
#ifdef RIVR_JS_WASM
  for (const auto& aw : atomicWaiters)
    if (!aw.resolved && aw.token && aw.token->notified.load(std::memory_order_acquire))
      return true;
#endif
  return false;
}

void JSRuntime::drainReadyAtomicWaiters() {
#ifdef RIVR_JS_WASM
  for (size_t i = 0; i < atomicWaiters.size();) {
    if (!atomicWaiters[i].resolved && atomicWaiters[i].token &&
        atomicWaiters[i].token->notified.load(std::memory_order_acquire)) {
      AtomicWaiter aw = std::move(atomicWaiters[i]);
      atomicWaiters.erase(atomicWaiters.begin() + (ptrdiff_t)i);
      if (aw.timerId != 0) {
        cancelledTimers.insert(aw.timerId);
        for (auto& tm : timers)
          if (tm.id == aw.timerId)
            tm.cancelled = true;
      }
      resolvePromise(aw.promiseObj, fromPtr(TAG_STR, newString("ok")));
    } else {
      i++;
    }
  }
#endif
}

void JSRuntime::cancelAllAtomicWaiters() {
#ifdef RIVR_JS_WASM
  for (auto& aw : atomicWaiters)
    if (aw.token)
      rivr_wasm::globalAtomicCancelAsync(aw.addr, aw.token);
#endif
  atomicWaiters.clear();
}

[[gnu::noinline, gnu::cold]] JSVal natAtomicsWaitTimeoutCb(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSObject* pObj = asPtr<JSObject>(rt->curNativeCl->upvals[0]->val);
  for (size_t i = 0; i < rt->atomicWaiters.size(); i++) {
    if (rt->atomicWaiters[i].promiseObj == pObj && !rt->atomicWaiters[i].resolved) {
      AtomicWaiter aw = std::move(rt->atomicWaiters[i]);
      rt->atomicWaiters.erase(rt->atomicWaiters.begin() + (ptrdiff_t)i);
      bool wasNotified = false;
#ifdef RIVR_JS_WASM
      if (aw.token) {
        rivr_wasm::globalAtomicCancelAsync(aw.addr, aw.token);
        wasNotified = aw.token->notified.load(std::memory_order_acquire);
      }
#endif
      rt->resolvePromise(pObj, fromPtr(TAG_STR, rt->newString(wasNotified ? "ok" : "timed-out")));
      break;
    }
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal natAtomicsWaitAsync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSTypedArray* t = nullptr;
  size_t idx = 0;
  bool isShared = false;
  const void* addr = validateAtomicsWaitTarget(rt, a, n, true, t, idx, isShared);
  JSVal expVal = n > 2 ? a[2] : JS_UNDEF;
  int64_t exp64 = 0;
  int32_t exp32 = 0;
  if (t->kind == TA_I64)
    exp64 = bigFromVal(rt->toBigIntValue(expVal)).toI64();
  else
    exp32 = toInt32(fromNum(rt->toNumberVal(expVal)));
  double timeout = INFINITY;
  if (n > 3 && a[3] != JS_UNDEF) {
    double tv = rt->toNumberVal(a[3]);
    timeout = std::isnan(tv) ? INFINITY : std::max(0.0, tv);
  }
  atomicsAgain(rt, t, idx);
  addr = (const uint8_t*)t->data + idx * taElemSize(t->kind);
  auto makeRes = [&](bool isAsync, JSVal val) {
    JSObject* o = rt->newObject(0, rt->objProto);
    JSVal roots[2] = {fromPtr(TAG_OBJ, o), val};
    GcFrame gf{rt->gcTop, roots, 2};
    rt->gcTop = &gf;
    rt->setObjProp(o, rt->internProp("async"), isAsync ? JS_TRUE : JS_FALSE);
    rt->setObjProp(o, rt->propValue, roots[1]);
    rt->gcTop = gf.prev;
    return roots[0];
  };
#ifdef RIVR_JS_WASM
  if (timeout == 0.0) {
    bool eq = (t->kind == TA_I64)
        ? (__atomic_load_n((int64_t*)t->data + idx, __ATOMIC_SEQ_CST) == exp64)
        : (__atomic_load_n((int32_t*)t->data + idx, __ATOMIC_SEQ_CST) == exp32);
    return makeRes(false, fromPtr(TAG_STR, rt->newString(eq ? "timed-out" : "not-equal")));
  }
  auto token = (t->kind == TA_I64)
      ? rivr_wasm::globalAtomicWaitAsync64(addr, exp64, rt->hostWakeup)
      : rivr_wasm::globalAtomicWaitAsync32(addr, exp32, rt->hostWakeup);
  if (!token)
    return makeRes(false, fromPtr(TAG_STR, rt->newString("not-equal")));
#else
  bool eq = (t->kind == TA_I64)
      ? (__atomic_load_n((int64_t*)t->data + idx, __ATOMIC_SEQ_CST) == exp64)
      : (__atomic_load_n((int32_t*)t->data + idx, __ATOMIC_SEQ_CST) == exp32);
  if (!eq)
    return makeRes(false, fromPtr(TAG_STR, rt->newString("not-equal")));
  if (timeout == 0.0)
    return makeRes(false, fromPtr(TAG_STR, rt->newString("timed-out")));
#endif
  JSObject* p = rt->newPromise();
  JSVal pv = fromPtr(TAG_OBJ, p);
  GcFrame gf{rt->gcTop, &pv, 1};
  rt->gcTop = &gf;
  u32 tid = 0;
  if (std::isfinite(timeout)) {
    JSClosure* cb = rt->newClosure(nullptr, natAtomicsWaitTimeoutCb, 1);
    cb->upvals[0] = rt->newUpval(pv);
    JSTimer tm;
    tm.id = tid = rt->nextTimerId++;
    tm.seq = rt->nextTimerSeq++;
    tm.delayMs = timeout;
    tm.fireAtMs = vmNowMs() + timeout;
    tm.fn = fromPtr(TAG_FUNC, cb);
    rt->pushTimer(std::move(tm));
  }
#ifdef RIVR_JS_WASM
  rt->atomicWaiters.push_back(AtomicWaiter{addr, p, tid, false, std::move(token)});
#else
  rt->atomicWaiters.push_back(AtomicWaiter{addr, p, tid, false});
#endif
  rt->gcTop = gf.prev;
  return makeRes(true, pv);
}

[[gnu::noinline, gnu::cold]] JSVal natAtomicsNotify(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSTypedArray* t = nullptr;
  size_t idx = 0;
  bool isShared = false;
  const void* addr = validateAtomicsWaitTarget(rt, a, n, false, t, idx, isShared);
  uint64_t count = UINT64_MAX;
  if (n > 2 && a[2] != JS_UNDEF) {
    double c = rt->toNumberVal(a[2]);
    if (std::isnan(c) || c <= 0.0)
      count = 0;
    else if (std::isfinite(c))
      count = (uint64_t)c;
  }
  if (!isShared || count == 0)
    return fromNum(0.0);
  uint64_t woken = 0;
#ifdef RIVR_JS_WASM
  woken += rivr_wasm::globalAtomicNotify(addr, (uint32_t)std::min<uint64_t>(count, UINT32_MAX));
  rt->drainReadyAtomicWaiters();
#else
  for (size_t i = 0; i < rt->atomicWaiters.size() && woken < count;) {
    if (!rt->atomicWaiters[i].resolved && rt->atomicWaiters[i].addr == addr) {
      AtomicWaiter aw = rt->atomicWaiters[i];
      rt->atomicWaiters.erase(rt->atomicWaiters.begin() + (ptrdiff_t)i);
      if (aw.timerId != 0) {
        rt->cancelledTimers.insert(aw.timerId);
        for (auto& tm : rt->timers)
          if (tm.id == aw.timerId)
            tm.cancelled = true;
      }
      rt->resolvePromise(aw.promiseObj, fromPtr(TAG_STR, rt->newString("ok")));
      woken++;
    } else {
      i++;
    }
  }
#endif
  return fromNum((double)woken);
}

[[gnu::noinline, gnu::cold]] JSVal natAtomicsPause(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int64_t iters = 1;
  if (n > 0 && a[0] != JS_UNDEF) {
    if (!isNum(a[0]))
      rt->throwTypeError("Atomics.pause argument must be an integral number");
    double d = asNum(a[0]);
    if (!std::isfinite(d) || std::trunc(d) != d)
      rt->throwTypeError("Atomics.pause argument must be an integral number");
    iters = std::min<int64_t>(std::max<int64_t>((int64_t)d, 0), 1000);
  }
  for (int64_t i = 0; i < iters; i++) {
#if defined(__x86_64__) || defined(__i386__)
    __builtin_ia32_pause();
#elif defined(__aarch64__)
    asm volatile("yield");
#else
    __atomic_signal_fence(__ATOMIC_SEQ_CST);
#endif
  }
  return JS_UNDEF;
}

JSVal natDvCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto* ab = n > 0 ? asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(a[0]) : nullptr;
  if (!ab)
    rt->throwTypeError("First argument to DataView constructor must be an ArrayBuffer");
  const double off = toIndexNum(rt, n > 1 ? a[1] : JS_UNDEF, "Start offset is outside the bounds of the buffer");
  const auto check = [&] {
    if (ab->detached)
      rt->throwTypeError("Cannot construct DataView on detached ArrayBuffer");
    if (off > ab->byteLen)
      rt->throwRangeError("Start offset is outside the bounds of the buffer");
  };
  check();
  const bool hasLen = n > 2 && a[2] != JS_UNDEF;
  const double len = hasLen ? toIndexNum(rt, a[2], "Invalid DataView length") : 0;  // may run code
  check();
  if (off + len > ab->byteLen)
    rt->throwRangeError("Invalid DataView length");
  return fromPtr(TAG_OBJ, rt->newDataView(asPtr<JSObject>(a[0]), (u32)off, hasLen ? (u32)len : ab->byteLen - (u32)off, !hasLen && ab->resizable));
}

// --- Proxy & Reflect Builtins ---

JSVal natProxyCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (th != JS_TRUE)
    rt->throwTypeError("Constructor Proxy requires 'new'");
  if (n < 2 || !isObjectLike(a[0]) || !isObjectLike(a[1]))
    rt->throwTypeError("Cannot create proxy with a non-object as target or handler");
  JSObject* p = rt->newObject(rt->proxyShapeId, nullptr);
  p->flags |= OBJ_PROXY;
  attachNative<JSProxy, NK_PROXY>(p, JSProxy{a[0], a[1], false, JSRuntime::isCallableTarget(a[0])});
  return fromPtr(TAG_OBJ, p);
}

JSVal natProxyRevokeFn(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSClosure* cl = rt->curNativeCl;
  JSVal pv = cl->upvals[0]->val;
  if (isTag(pv, TAG_OBJ)) {
    if (auto* pr = asNative<JSProxy, NK_PROXY>(asPtr<JSObject>(pv))) {
      pr->revoked = true;
      pr->target = JS_NULL;
      pr->handler = JS_NULL;
    }
    cl->upvals[0]->val = JS_NULL;
  }
  return JS_UNDEF;
}

JSVal natProxyRevocable(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]) || !isObjectLike(a[1]))
    rt->throwTypeError("Cannot create proxy with a non-object as target or handler");
  JSVal pv = natProxyCtor(rt, JS_TRUE, a, n);
  JSObject* res = rt->newObject(0, rt->objProto);
  JSVal rv = fromPtr(TAG_OBJ, res);
  JSVal roots[2] = {pv, rv};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSClosure* rev = rt->newClosure(nullptr, natProxyRevokeFn, 1);
  rev->upvals[0] = rt->newUpval(pv);
  rt->setObjProp(res, rt->internProp("proxy"), pv);
  rt->setObjProp(res, rt->internProp("revoke"), fromPtr(TAG_FUNC, rev));
  rt->gcTop = gf.prev;
  return rv;
}

// IsConstructor of ECMA-262: also of Symbol and BigInt, which only refuse the call
bool isConstructorVal(const JSRuntime* rt, JSVal v) {
  for (;;) {
    if (isTag(v, TAG_OBJ)) {
      const auto* px = (asPtr<JSObject>(v)->flags & OBJ_PROXY) ? asNativeVal<JSProxy, NK_PROXY>(v) : nullptr;
      if (!px)
        return false;
      v = px->target;
      continue;
    }
    if (!isTag(v, TAG_FUNC))
      return false;
    const JSClosure* cl = asPtr<JSClosure>(v);
    if (cl->proto)
      return !(cl->proto->isArrow || cl->proto->isMethod || cl->proto->isGen || cl->proto->isAsync);
    if (cl->native == natBoundFn && cl->nupvals >= 3) {
      v = cl->upvals[0]->val;
      continue;
    }
    return (cl->flags & CL_CTOR) || cl == rt->symCtor || cl == rt->bigIntCtor;
  }
}

JSVal natReflectConstruct(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("Reflect.construct requires at least 2 arguments");
  if (n > 2 && !isConstructorVal(rt, a[2]))
    rt->throwTypeError("The new.target of Reflect.construct is not a constructor");
  OnFrame<std::vector<JSVal>> args(rt);
  argsFromArrayLike(rt, a[1], args);
  GcFrame gf{rt->gcTop, args.data(), args.size()};
  rt->gcTop = &gf;
  JSVal nt = n > 2 ? a[2] : a[0];
  JSVal r = rt->construct(a[0], args.empty() ? nullptr : args.data(), (u32)args.size(), nt);
  rt->gcTop = gf.prev;
  return r;
}

JSVal natReflectPreventExtensions(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.preventExtensions called on non-object");
  if (isTag(a[0], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(a[0]);
    if (o->flags & OBJ_PROXY)
      return rt->proxyPreventExtensions(o) ? JS_TRUE : JS_FALSE;
  }
  if (isTag(a[0], TAG_TYPED) && !taFixedLength(asPtr<JSTypedArray>(a[0])))
    return JS_FALSE;
  natObjectPreventExtensions(rt, JS_UNDEF, a, 1);
  return JS_TRUE;
}

JSVal natReflectGet(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[0]))
    rt->throwTypeError("Reflect.get called on non-object");
  JSVal rec = n > 2 ? a[2] : a[0];
  if (isTag(a[0], TAG_OBJ) && !(asPtr<JSObject>(a[0])->flags & OBJ_PROXY))
    return rt->getObjProp(asPtr<JSObject>(a[0]), rt->propKeyId(a[1]), nullptr, rec);
  JSVal key = isSym(a[1]) ? a[1] : fromPtr(TAG_STR, rt->newString(rt->toString(a[1])));
  GcFrame gf{rt->gcTop, &key, 1};
  rt->gcTop = &gf;
  const JSVal r = rt->getWithReceiver(a[0], key, rec);
  rt->gcTop = gf.prev;
  return r;
}

// The end of ECMA-262 10.1.9.2: the value becomes a property of the receiver itself, no prototype is asked
bool setOnReceiver(JSRuntime* rt, JSVal key, JSVal val, JSVal rec) {
  JSVal roots[4] = {rec, key, val, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSVal& desc = roots[3];
  desc = natObjectGetOwnPropDesc(rt, JS_UNDEF, roots, 2);
  bool ok = true;
  if (desc == JS_UNDEF) {
    desc = makeDataDesc(rt, roots[2], true, true, true);
  } else {
    JSObject* d = asPtr<JSObject>(desc);
    const u32 pidWritable = rt->propWritable;
    ok = rt->objHasOwn(d, pidWritable) && isTruthy(rt->getObjProp(d, pidWritable));
    if (ok) {
      desc = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
      createDataProp(*rt, asPtr<JSObject>(desc), rt->internProp("value"), roots[2]);
    }
  }
  ok = ok && definePropertyCore(rt, roots[0], roots[1], desc, false);
  rt->gcTop = gf.prev;
  return ok;
}

// ECMA-262 10.1.9.2 OrdinarySetWithOwnDescriptor, for any receiver
bool ordinarySet(JSRuntime* rt, JSVal target, JSVal key, JSVal val, JSVal rec) {
  JSVal roots[5] = {target, key, val, rec, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  JSVal& desc = roots[4];
  if (!isSym(key))
    roots[1] = fromPtr(TAG_STR, rt->newString(rt->toString(key)));
  const u32 pid = rt->propKeyId(roots[1]), pidWritable = rt->propWritable,
            pidGet = rt->propGet, pidSet = rt->propSet;
  auto done = [&](bool ok) {
    rt->gcTop = gf.prev;
    return ok;
  };
  for (;;) {
    desc = natObjectGetOwnPropDesc(rt, JS_UNDEF, roots, 2);
    if (desc != JS_UNDEF)
      break;
    roots[0] = rt->getProtoVal(roots[0]);
    if (isTag(roots[0], TAG_OBJ))
      return done(rt->setObjPropBool(asPtr<JSObject>(roots[0]), pid, roots[2], nullptr, roots[3]));
    if (!isObjectLike(roots[0]))
      break;
  }
  if (desc != JS_UNDEF) {
    JSObject* d = asPtr<JSObject>(desc);
    if (rt->objHasOwn(d, pidGet) || rt->objHasOwn(d, pidSet)) {
      const JSVal setter = rt->getObjProp(d, pidSet);
      if (setter != JS_UNDEF)
        rt->call(setter, roots[3], &roots[2], 1);
      return done(setter != JS_UNDEF);
    }
    if (!isTruthy(rt->getObjProp(d, pidWritable)))
      return done(false);
  }
  return done(isObjectLike(roots[3]) && setOnReceiver(rt, roots[1], roots[2], roots[3]));
}

JSVal JSRuntime::proxyGetProtoOf(JSObject* pObj) {
  checkStack();
  auto* pr = requireProxy(pObj, "getPrototypeOf");
  if (pr->ns)
    return JS_NULL;
  JSVal target = pr->target, handler = pr->handler;
  if (pr->globalOf != ~0u)
    return natObjectGetProto(this, JS_UNDEF, &target, 1);
  JSVal trap = getProp(handler, propGetProtoOf);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'getPrototypeOf' trap is not a function");
    JSVal res = call(trap, handler, &target, 1);
    if (res != JS_NULL && !isObjectLike(res))
      throwTypeError("Proxy 'getPrototypeOf' trap returned non-object/non-null");
    if (natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_FALSE) {
      JSVal tgtP = natObjectGetProto(this, JS_UNDEF, &target, 1);
      if (res != tgtP)
        throwTypeError("Proxy 'getPrototypeOf' trap result violates non-extensible target invariant");
    }
    return res;
  }
  return natObjectGetProto(this, JS_UNDEF, &target, 1);
}

bool JSRuntime::proxySetProtoOf(JSObject* pObj, JSVal proto) {
  checkStack();
  auto* pr = requireProxy(pObj, "setPrototypeOf");
  if (pr->ns)
    return proto == JS_NULL;
  JSVal target = pr->target, handler = pr->handler;
  if (pr->globalOf != ~0u)
    return setProtoCore(this, target, proto, false);
  JSVal trap = getProp(handler, propSetProtoOf);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'setPrototypeOf' trap is not a function");
    JSVal a[2] = {target, proto};
    bool ok = isTruthy(call(trap, handler, a, 2));
    if (ok && natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_FALSE) {
      JSVal tgtP = natObjectGetProto(this, JS_UNDEF, &target, 1);
      if (proto != tgtP)
        throwTypeError("Proxy 'setPrototypeOf' trap returned true for non-extensible target");
    }
    return ok;
  }
  return setProtoCore(this, target, proto, false);
}

bool JSRuntime::proxyIsExtensible(JSObject* pObj) {
  checkStack();
  auto* pr = requireProxy(pObj, "isExtensible");
  if (pr->ns)
    return false;
  JSVal target = pr->target, handler = pr->handler;
  if (pr->globalOf != ~0u)
    return natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE;
  JSVal trap = getProp(handler, propIsExtensible);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'isExtensible' trap is not a function");
    bool res = isTruthy(call(trap, handler, &target, 1));
    bool tgtExt = natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE;
    if (res != tgtExt)
      throwTypeError("Proxy 'isExtensible' trap result does not match target extensibility");
    return res;
  }
  return natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE;
}

bool JSRuntime::proxyPreventExtensions(JSObject* pObj) {
  checkStack();
  auto* pr = requireProxy(pObj, "preventExtensions");
  if (pr->ns)
    return true;
  if (pr->globalOf != ~0u)
    return globalPreventExtensions(pr->globalOf);
  JSVal target = pr->target, handler = pr->handler;
  JSVal trap = getProp(handler, propPreventExtensions);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'preventExtensions' trap is not a function");
    bool res = isTruthy(call(trap, handler, &target, 1));
    if (res && natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE)
      throwTypeError("Proxy 'preventExtensions' trap returned true for extensible target");
    return res;
  }
  return natReflectPreventExtensions(this, JS_UNDEF, &target, 1) == JS_TRUE;
}

// IsCompatiblePropertyDescriptor (ECMA-262 10.1.6.2), `now` is null without the property
static bool isCompatibleDesc(JSRuntime* rt, bool extensible, const PropDesc& d, const PropDesc* now) {
  if (!now)
    return extensible;
  if (now->c)
    return true;
  const bool acc = d.hasGet || d.hasSet, data = d.hasVal || d.hasW, nowAcc = now->hasGet || now->hasSet;
  if ((d.hasConf && d.c) || (d.hasEnum && d.e != now->e) || ((acc || data) && acc != nowAcc))
    return false;
  const auto same = [&](bool has, u8 which) { return !has || sameValEq(rt, d.v[which], now->v[which]); };
  if (nowAcc)
    return same(d.hasGet, PropDesc::kGet) && same(d.hasSet, PropDesc::kSet);
  return now->w || (!(d.hasW && d.w) && same(d.hasVal, PropDesc::kValue));
}

JSVal JSRuntime::proxyGetOwnPropDesc(JSObject* pObj, JSVal keyVal) {
  checkStack();
  auto* pr = requireProxy(pObj, "getOwnPropertyDescriptor");
  if (pr->ns) {
    const u32 pid = propKeyId(keyVal);
    if (!nsHas(*pr->ns, pid))
      return JS_UNDEF;
    return makeDataDesc(this, nsGet(*pr->ns, pid), pid != propSymToStringTag, pid != propSymToStringTag, false);
  }
  if (pr->globalOf != ~0u)
    return globalGetOwnDesc(pr->globalOf, keyVal);
  JSVal target = pr->target, handler = pr->handler;
  JSVal trap = getProp(handler, propGetOwnPropDesc);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'getOwnPropertyDescriptor' trap is not a function");
    JSVal a[2] = {target, keyVal};
    JSVal res = call(trap, handler, a, 2);
    if (res != JS_UNDEF && !isTag(res, TAG_OBJ))
      throwTypeError("Proxy 'getOwnPropertyDescriptor' trap returned non-object");
    PropDesc now, given;
    GcFrame gfNow{gcTop, now.v, PropDesc::kValues}, gfGiven{&gfNow, given.v, PropDesc::kValues};
    gcTop = &gfGiven;
    const JSVal tgtDesc = natObjectGetOwnPropDesc(this, JS_UNDEF, a, 2);
    const bool has = tgtDesc != JS_UNDEF;
    if (has)
      readPropDesc(this, tgtDesc, now);
    if (res == JS_UNDEF) {
      if (has && (!now.c || natObjectIsExtensible(this, JS_UNDEF, &target, 1) != JS_TRUE))
        throwTypeError("Proxy 'getOwnPropertyDescriptor' trap returned undefined for non-configurable or non-extensible target property");
      gcTop = gfNow.prev;
      return JS_UNDEF;
    }
    const bool extensible = natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE;
    readPropDesc(this, res, given);
    // CompletePropertyDescriptor
    given.hasEnum = given.hasConf = true;
    const bool accessor = given.hasGet || given.hasSet;
    given.hasGet = given.hasSet = accessor;
    given.hasVal = given.hasW = !accessor;
    if (!isCompatibleDesc(this, extensible, given, has ? &now : nullptr))
      throwTypeError("Proxy 'getOwnPropertyDescriptor' trap returned a descriptor that is incompatible with the target property");
    if (!given.c && (!has || now.c || (given.hasW && !given.w && now.w)))
      throwTypeError("Proxy 'getOwnPropertyDescriptor' trap reported a property as non-configurable that the target has otherwise");
    res = propDescObject(this, given);
    gcTop = gfNow.prev;
    return res;
  }
  JSVal a[2] = {target, keyVal};
  return natObjectGetOwnPropDesc(this, JS_UNDEF, a, 2);
}

// Only what changes nothing is accepted
bool JSRuntime::nsDefine(const JSModuleNs& ns, u32 pid, JSVal desc) {
  if (!nsHas(ns, pid))
    return false;
  JSVal roots[2] = {desc, nsGet(ns, pid)};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  const bool own = pid != propSymToStringTag;
  const auto has = [&](u32 id) { return evalBin(B_IN, propKeyToVal(id), roots[0]) == JS_TRUE; };
  const auto flagIs = [&](const char* name, bool want) {
    const u32 id = internProp(name);
    return !has(id) || isTruthy(getProp(roots[0], id)) == want;
  };
  const bool ok = flagIs("configurable", false) && flagIs("enumerable", own) && !has(propGet) && !has(propSet) && flagIs("writable", own) &&
                  (!has(propValue) || jsSameValue(getProp(roots[0], propValue), roots[1]));
  gcTop = gf.prev;
  return ok;
}

bool JSRuntime::proxyDefineProperty(JSObject* pObj, JSVal keyVal, JSVal descVal) {
  checkStack();
  auto* pr = requireProxy(pObj, "defineProperty");
  if (pr->ns)
    return nsDefine(*pr->ns, propKeyId(keyVal), descVal);
  if (pr->globalOf != ~0u)
    return globalDefine(pr->globalOf, keyVal, descVal);
  JSVal target = pr->target, handler = pr->handler;
  JSVal trap = getProp(handler, propDefineProperty);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'defineProperty' trap is not a function");
    JSVal a[3] = {target, keyVal, descVal};
    bool ok = isTruthy(call(trap, handler, a, 3));
    if (ok) {
      JSVal ga[2] = {target, keyVal};
      PropDesc now, given;
      GcFrame gfNow{gcTop, now.v, PropDesc::kValues}, gfGiven{&gfNow, given.v, PropDesc::kValues};
      gcTop = &gfGiven;
      readPropDesc(this, descVal, given);
      const JSVal tgtDesc = natObjectGetOwnPropDesc(this, JS_UNDEF, ga, 2);
      const bool extensible = natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE, has = tgtDesc != JS_UNDEF, fixes = given.hasConf && !given.c;
      if (has)
        readPropDesc(this, tgtDesc, now);
      if (!isCompatibleDesc(this, extensible, given, has ? &now : nullptr))
        throwTypeError("Proxy 'defineProperty' trap added a property that is incompatible with the target");
      if (fixes && (!has || now.c))
        throwTypeError("Proxy 'defineProperty' trap cannot define a property as non-configurable that the target has not so");
      if (has && now.hasW && !now.c && now.w && given.hasW && !given.w)
        throwTypeError("Proxy 'defineProperty' trap cannot define a property as non-writable that the target has writable");
      gcTop = gfNow.prev;
    }
    return ok;
  }
  return definePropertyCore(this, target, keyVal, descVal, false);
}

JSVal JSRuntime::proxyOwnKeys(JSObject* pObj) {
  checkStack();
  auto* pr = requireProxy(pObj, "ownKeys");
  if (pr->ns) {
    const std::shared_ptr<JSModuleNs> ns = pr->ns;
    JSArray* keys = newArray((u32)ns->members.size() + 1);
    u32 n = 0;
    for (const auto& m : ns->members)
      keys->data[n++] = propKeyToVal(m.first);
    keys->data[n] = propKeyToVal(propSymToStringTag);
    keys->flags |= ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
    return fromPtr(TAG_ARR, keys);
  }
  if (pr->globalOf != ~0u)
    return globalOwnKeys(pr->globalOf);
  JSVal target = pr->target, handler = pr->handler;
  JSVal trap = getProp(handler, propOwnKeys);
  if (!isNullish(trap)) {
    if (!isCallable(trap))
      throwTypeError("Proxy 'ownKeys' trap is not a function");
    JSVal raw = call(trap, handler, &target, 1);
    if (!isObjectLike(raw))
      throwTypeError("Proxy 'ownKeys' trap returned non-object");
    GcFrame gfR{gcTop, &raw, 1};
    gcTop = &gfR;
    uint64_t len = toGenericLen(this, raw);
    if (len > kMaxDenseArr)
      throwRangeError("Invalid array length");
    JSArray* out = newArray();
    JSVal outV = fromPtr(TAG_ARR, out);
    GcFrame gfO{gcTop, &outV, 1};
    gcTop = &gfO;
    std::unordered_set<u32> seenPids;
    for (u32 i = 0; i < (u32)len; i++) {
      JSVal el = getElem(raw, fromNum((double)i));
      if (!isTag(el, TAG_STR) && !isSym(el))
        throwTypeError("Proxy 'ownKeys' trap returned non-string/non-symbol key");
      u32 pid = propKeyId(el);
      if (!seenPids.insert(pid).second)
        throwTypeError("Proxy 'ownKeys' trap returned duplicate key");
      arrAppend(out, el);
    }
    bool tgtExt = natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE;
    JSVal tgtKeysV = natReflectOwnKeys(this, JS_UNDEF, &target, 1);
    if (isTag(tgtKeysV, TAG_ARR)) {
      JSArray* tka = asPtr<JSArray>(tgtKeysV);
      std::unordered_set<u32> tgtPids;
      for (u32 i = 0; i < tka->len; i++) {
        JSVal tk = tka->data[i];
        u32 tpid = propKeyId(tk);
        tgtPids.insert(tpid);
        JSVal ga[2] = {target, tk};
        JSVal td = natObjectGetOwnPropDesc(this, JS_UNDEF, ga, 2);
        bool nonCfg = (td != JS_UNDEF && !isTruthy(getProp(td, propConfigurable)));
        if ((nonCfg || !tgtExt) && !seenPids.count(tpid))
          throwTypeError("Proxy 'ownKeys' trap omitted non-configurable or non-extensible target key");
      }
      if (!tgtExt) {
        for (u32 spid : seenPids)
          if (!tgtPids.count(spid))
            throwTypeError("Proxy 'ownKeys' trap returned extra key for non-extensible target");
      }
    }
    gcTop = gfR.prev;
    return outV;
  }
  return natReflectOwnKeys(this, JS_UNDEF, &target, 1);
}

// --- Builtin Iterators & Generator Prototype ---

JSVal JSRuntime::newShaped(u32 sid, std::initializer_list<JSVal> vals) {
  JSObject* o = nullptr;
  if (__builtin_expect(objBump < objEnd, 1)) {
    o = objBump++;
  } else if (objPool.freeList) {
    o = objPool.popFree();
  } else {
    GcFrame gf{gcTop, const_cast<JSVal*>(vals.begin()), vals.size()};
    gcTop = &gf;
    o = refillObjSlot();
    gcTop = gf.prev;
  }
  o->shapeId = sid;
  o->cap = INLINE_SLOTS;
  o->slots = o->inlineSlots;
  u32 n = 0, fl = GC_LIVE;
  for (const JSVal v : vals) {
    o->inlineSlots[n++] = v;
    if (isHeapVal(v))
      fl |= OBJ_HAS_HEAP;
  }
  o->proto = objProto;
  o->flags = fl;
  o->nativeKind = NK_NONE;
  o->nativeData = nullptr;
  return fromPtr(TAG_OBJ, o);
}

JSVal JSRuntime::makeIterResult(JSVal val, bool done) { return newShaped(iterResultShapeId, {val, done ? JS_TRUE : JS_FALSE}); }

// The next value of a built-in iterator, or JS_RET_SENTINEL at the end
JSVal seqIterStep(JSRuntime* rt, JSSeqIter* si) {
  const JSVal src = si->src;
  const u8 mode = si->mode;
  const auto pair = [&](JSVal a, JSVal b) {
    JSVal r[2] = {a, b};
    GcFrame gf{rt->gcTop, r, 2};
    rt->gcTop = &gf;
    JSArray* p = rt->newArray(2);
    p->data[0] = r[0];
    p->data[1] = r[1];
    rt->gcTop = gf.prev;
    return fromPtr(TAG_ARR, p);
  };
  if (si->kind == SIK_MAP || si->kind == SIK_SET) {
    if (auto* m = asNativeVal<JSMap, NK_MAP>(src)) {
      if (const u32 i = m->next(si->at); i != ~0u) {
        const JSMapEntry e = m->entries[i];
        return mode == 2 ? pair(e.first, e.second) : mode == 1 ? e.first : e.second;
      }
    } else if (auto* s = asNativeVal<JSSet, NK_SET>(src)) {
      if (const u32 i = s->next(si->at); i != ~0u) {
        const JSVal e = s->entries[i];
        return mode == 2 ? pair(e, e) : e;
      }
    }
    si->src = JS_UNDEF;
    return JS_RET_SENTINEL;
  }
  if (src == JS_UNDEF)
    return JS_RET_SENTINEL;
  if (si->kind == SIK_PARAMS) {  // Web IDL 3.7.10.2: looks at the list of that moment, also behind its end
    const auto& entries = asNativeVal<JSUrlParams, NK_URL_PARAMS>(src)->entries;
    if (si->idx >= entries.size())
      return JS_RET_SENTINEL;
    const auto& [name, value] = entries[si->idx++];
    JSVal r[2] = {mode ? fromPtr(TAG_STR, rt->newString(name)) : JS_UNDEF, JS_UNDEF};
    if (mode == 1)
      return r[0];
    GcFrame gf{rt->gcTop, r, 2};
    rt->gcTop = &gf;
    r[1] = fromPtr(TAG_STR, rt->newString(value));
    const JSVal out = mode == 2 ? pair(r[0], r[1]) : r[1];
    rt->gcTop = gf.prev;
    return out;
  }
  u32 idx = si->idx;
  if (isTag(src, TAG_STR) && mode == 0) {
    JSString* s = asPtr<JSString>(src);
    if (idx >= s->len) {
      si->src = JS_UNDEF;
      return JS_RET_SENTINEL;
    }
    JSString* ch = nextStrCodePoint(rt, s, idx);
    si->idx = idx;
    return fromPtr(TAG_STR, ch);
  }
  if (isTag(src, TAG_TYPED))
    taThis(rt, src, "values");
  u32 len = isTag(src, TAG_ARR)     ? asPtr<JSArray>(src)->len
            : isTag(src, TAG_TYPED) ? asPtr<JSTypedArray>(src)->len
            : isTag(src, TAG_OBJ)   ? (u32)std::max(0.0, toNumber(rt->getObjProp(asPtr<JSObject>(src), rt->propLength)))
                                    : 0u;
  if (idx >= len) {
    si->src = JS_UNDEF;
    return JS_RET_SENTINEL;
  }
  si->idx = idx + 1;
  const JSVal key = fromNum((double)idx);
  return mode == 1 ? key : mode == 2 ? pair(key, rt->getElem(src, key)) : rt->getElem(src, key);
}

// next, return and throw of the async iterator around a sync one, upvalues: that one and the name
JSVal natAsyncFromSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSObject* p = rt->newPromise();
  const JSVal pv = fromPtr(TAG_OBJ, p);
  JSVal roots[5] = {rt->curNativeCl->upvals[0]->val, pv, n ? a[0] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  const u32 pid = rt->propKeyId(rt->curNativeCl->upvals[1]->val);
  volatile JSVal toClose = JS_UNDEF;  // the iterator, if an error now ends the iteration
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    const JSVal fn = pid == rt->propNext ? rt->curNativeCl->upvals[2]->val : rt->getProp(roots[0], pid);
    if (pid != rt->propNext && isNullish(fn)) {
      if (pid != rt->propReturn) {
        rt->closeIterator(roots[0], false);
        rt->throwTypeError("The iterator does not provide a 'throw' method.");
      }
      rt->errTop = ef.prev;
      rt->resolvePromise(p, rt->makeIterResult(roots[2], true));
      rt->gcTop = gf.prev;
      return pv;
    }
    const JSVal step = roots[3] = rt->call(fn, roots[0], &roots[2], n ? 1 : 0);
    if (!isObjectLike(step))
      rt->throwIterResult(step);
    const bool done = isTruthy(rt->getProp(step, rt->propDone));
    const JSVal val = roots[3] = rt->getProp(step, rt->propValue);
    const bool closes = !done && pid != rt->propReturn;
    if (closes)
      toClose = roots[0];
    roots[4] = natPromiseResolve(rt, fromPtr(TAG_FUNC, rt->promiseCtor), &val, 1);
    toClose = JS_UNDEF;
    JSClosure* wrap = rt->newClosure(nullptr, natAsyncWrapResult, 1);
    roots[3] = fromPtr(TAG_FUNC, wrap);
    wrap->upvals[0] = rt->newUpval(done ? JS_TRUE : JS_FALSE);
    JSClosure* close = closes ? rt->newClosure(nullptr, natAsyncCloseSync, 1) : nullptr;
    if (close)
      close->upvals[0] = rt->newUpval(roots[0]);
    rt->errTop = ef.prev;
    rt->addReaction(asPtr<JSObject>(roots[4]), p, roots[3], close ? fromPtr(TAG_FUNC, close) : JS_UNDEF, rt->alsContext);
  } else {
    rt->errTop = ef.prev;
    if (toClose != JS_UNDEF)
      rt->closeIterator(toClose, true);
    rt->rejectPromise(p, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
  return pv;
}

// With `orNone`, undefined for what has neither method
JSVal JSRuntime::getAsyncIterator(JSVal iterable, bool orNone) {
  if (isNullish(iterable))
    throwNotIterable(iterable);
  const JSVal afn = getProp(iterable, propSymAsyncIterator);
  if (!isNullish(afn)) {
    if (!isCallable(afn))
      throwTypeError("The method Symbol.asyncIterator is not a function");
    const JSVal it = call(afn, iterable, nullptr, 0);
    if (!isObjectLike(it))
      throwTypeError("Result of the Symbol.asyncIterator method is not an object");
    return it;
  }
  JSVal fn = getProp(iterable, propSymIterator);
  if (orNone && isNullish(fn))
    return JS_UNDEF;
  if (!isCallable(fn))
    throwNotIterable(iterable);
  fn = call(fn, iterable, nullptr, 0);
  if (!isObjectLike(fn))
    throwTypeError("Result of the Symbol.iterator method is not an object");
  return asyncFromSyncIterator(fn);
}

// CreateAsyncFromSyncIterator (ECMA-262 27.1.6.1)
JSVal JSRuntime::asyncFromSyncIterator(JSVal syncIter) {
  JSVal roots[2] = {syncIter, JS_UNDEF};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  const JSVal next = roots[1] = getProp(syncIter, propNext);
  JSObject* ait = newObject(0, objProto);
  JSVal av = fromPtr(TAG_OBJ, ait);
  JSVal r2[1] = {av};
  GcFrame gf2{gcTop, r2, 1};
  gcTop = &gf2;
  for (const u32 pid : {propNext, propReturn, internProp("throw")}) {
    JSClosure* fn = newClosure(nullptr, natAsyncFromSync, 3);
    setObjProp(ait, pid, fromPtr(TAG_FUNC, fn));
    fn->upvals[0] = newUpval(syncIter);
    fn->upvals[1] = newUpval(propKeyToVal(pid));
    fn->upvals[2] = newUpval(next);
  }
  setObjProp(ait, propSymAsyncIterator, fromPtr(TAG_FUNC, newClosure(nullptr, natSelfIter)));
  gcTop = gf.prev;
  return av;
}

JSVal JSRuntime::makeSeqIter(JSVal src, u8 mode, u8 kind) {
  JSVal roots[1] = {src};
  GcFrame gf{gcTop, roots, 1};
  gcTop = &gf;
  JSObject* proto = kind == SIK_STRING ? strIterProto
                    : kind == SIK_MAP  ? mapIterProto
                    : kind == SIK_SET  ? setIterProto
                    : kind == SIK_PARAMS ? paramsIterProto
                                       : arrIterProto;
  JSObject* it = newObject(0, proto ? proto : iterProto);
  JSSeqIter* si = attachRecord<JSSeqIter, NK_SEQ_ITER>(it);
  *si = JSSeqIter{roots[0], 0u, mode, kind};
  if (auto* m = asNativeVal<JSMap, NK_MAP>(roots[0]))
    si->at = m->begin();
  else if (auto* s = asNativeVal<JSSet, NK_SET>(roots[0]))
    si->at = s->begin();
  gcTop = gf.prev;
  return fromPtr(TAG_OBJ, it);
}

JSVal JSRuntime::getIterator(JSVal iterable) {
  if (isNullish(iterable))
    throwNotIterable(iterable);
  if (isTag(iterable, TAG_OBJ) && asNative<JSGenObj, NK_GEN>(asPtr<JSObject>(iterable))) {
    JSVal fn = getObjProp(asPtr<JSObject>(iterable), propSymIterator);
    if (isTag(fn, TAG_FUNC) && asPtr<JSClosure>(fn)->native == natSelfIter)
      return iterable;
  }
  JSVal fn = getProp(iterable, propSymIterator);
  if (!isCallable(fn))
    throwNotIterable(iterable);
  JSNativeFn nat = nativeOf(fn);
  if (isTag(iterable, TAG_TYPED) && nat == natTaIter)
    return natTaIter(this, iterable, nullptr, 0);
  if ((isTag(iterable, TAG_ARR) && nat == natArrIter) ||
      (isTag(iterable, TAG_STR) && (nat == natStrIter || nat == natArrIter)))
    return makeArrayIter(iterable);
  JSVal it = call(fn, iterable, nullptr, 0);
  if (!isObjectLike(it))
    throwTypeError("Result of the Symbol.iterator method is not an object");
  return it;
}

[[gnu::noinline, gnu::cold]] std::vector<JSVal> JSRuntime::iterableToVec(JSVal iterable) {
  OnFrame<std::vector<JSVal>> out(this);
  if (isNullish(iterable))
    throwNotIterable(iterable);
  JSVal roots[5] = {iterable, JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{gcTop, roots, 5};
  gcTop = &gf;
  JSVal fn = getProp(roots[0], propSymIterator);
  if (!isCallable(fn)) {
    gcTop = gf.prev;
    throwNotIterable(roots[0]);
  }
  JSNativeFn nat = nativeOf(fn);
  if (nat == natArrIter || nat == natTaIter || nat == natStrIter) {
    if (isTag(roots[0], TAG_ARR) && nat == natArrIter) {
      JSArray* a = asPtr<JSArray>(roots[0]);
      if (!(a->flags & (ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32))) {
        out.assign(a->data, a->data + a->len);
        gcTop = gf.prev;
        return out;
      }
      if (a->flags & ARR_I32) {
        out.resize(a->len);
        const int32_t* dp = reinterpret_cast<const int32_t*>(a->data);
        for (u32 i = 0; i < a->len; i++)
          out[i] = fromNum((double)dp[i]);
        gcTop = gf.prev;
        return out;
      }
      JSArray* acc = newArray(0);
      roots[1] = fromPtr(TAG_ARR, acc);
      arrEnsure(acc, a->len);
      for (u32 i = 0; i < a->len; i++) {
        JSVal el = getElem(roots[0], fromNum((double)i));
        arrAppend(acc, el);
      }
      out.assign(acc->data, acc->data + acc->len);
      gcTop = gf.prev;
      return out;
    }
    if (isTag(roots[0], TAG_TYPED) && nat == natTaIter) {
      JSTypedArray* t = taThis(this, roots[0], "values");
      u32 llen = t->len;
      JSArray* acc = newArray(0);
      roots[1] = fromPtr(TAG_ARR, acc);
      arrEnsure(acc, llen);
      for (u32 i = 0; i < llen; i++) {
        JSVal el = getElem(roots[0], fromNum((double)i));
        acc->data[acc->len++] = el;
        acc->flags |= arrValFlags(el);
      }
      out.assign(acc->data, acc->data + acc->len);
      gcTop = gf.prev;
      return out;
    }
    if (isTag(roots[0], TAG_STR)) {
      JSString* s = asPtr<JSString>(roots[0]);
      JSArray* acc = newArray(0);
      acc->flags |= ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT;
      roots[1] = fromPtr(TAG_ARR, acc);
      for (u32 i = 0; i < s->len;) {
        JSString* ch = nextStrCodePoint(this, s, i);
        arrAppend(acc, fromPtr(TAG_STR, ch));
      }
      out.assign(acc->data, acc->data + acc->len);
      gcTop = gf.prev;
      return out;
    }
  }
  if (isTag(roots[0], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(roots[0]);
    if (asNative<JSMap, NK_MAP>(o) && asPtr<JSClosure>(fn)->native == natMapIter) {
      JSVal ents = mapEntriesArr(this, roots[0]);
      JSArray* a = asPtr<JSArray>(ents);
      out.assign(a->data, a->data + a->len);
      gcTop = gf.prev;
      return out;
    }
    if (asNative<JSSet, NK_SET>(o) && asPtr<JSClosure>(fn)->native == natSetIter) {
      JSVal vals = setValuesArr(this, roots[0]);
      JSArray* a = asPtr<JSArray>(vals);
      out.assign(a->data, a->data + a->len);
      gcTop = gf.prev;
      return out;
    }
  }
  roots[1] = call(fn, roots[0], nullptr, 0);
  if (!isObjectLike(roots[1])) {
    gcTop = gf.prev;
    throwTypeError("Result of the Symbol.iterator method is not an object");
  }
  roots[2] = getProp(roots[1], propNext);
  JSArray* acc = newArray(0);
  roots[3] = fromPtr(TAG_ARR, acc);
  for (;;) {
    checkStack();
    roots[4] = call(roots[2], roots[1], nullptr, 0);
    if (!isObjectLike(roots[4])) {
      gcTop = gf.prev;
      throwIterResult(roots[4]);
    }
    if (isTruthy(getProp(roots[4], propDone)))
      break;
    if (acc->len >= kMaxDenseArr) {
      gcTop = gf.prev;
      throwRangeError("Invalid array length");
    }
    JSVal val = getProp(roots[4], propValue);
    arrAppend(acc, val);
  }
  out.assign(acc->data, acc->data + acc->len);
  gcTop = gf.prev;
  return out;
}

// --- ES2025 Iterator Helpers (Iterator.from + Iterator.prototype.*) ---

// The value of the next step (ECMA-262 7.4.9) unless not `wanted`, or JS_RET_SENTINEL at the end. Iterators of the engine need no object for it
JSVal iterStepValue(JSRuntime* rt, JSVal iter, JSVal next, bool wanted) {
  if (auto* si = asNativeVal<JSSeqIter, NK_SEQ_ITER>(iter); si && isPlainNext(si, next))
    return seqIterStep(rt, si);
  if (auto* h = asNativeVal<JSIterHelper, NK_ITER_HELPER>(iter); h && nativeOf(next) == natIterHelperNext)
    return iterHelperStep(rt, iter, h);
  JSVal res = rt->call(next, iter, nullptr, 0);
  if (!isObjectLike(res))
    rt->throwIterResult(res);
  GcFrame gf{rt->gcTop, &res, 1};
  rt->gcTop = &gf;
  const JSVal v = isTruthy(rt->getProp(res, rt->propDone)) ? JS_RET_SENTINEL : wanted ? rt->getProp(res, rt->propValue) : JS_UNDEF;
  rt->gcTop = gf.prev;
  return v;
}

JSVal makeIterHelper(JSRuntime* rt, JSIterHelper::Kind kind, JSVal iter, JSVal fn, double count) {
  JSVal roots[3] = {iter, fn, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  if (kind != JSIterHelper::Concat)
    roots[2] = rt->getProp(iter, rt->propNext);
  JSObject* o = rt->newObject(0, kind == JSIterHelper::Wrap ? rt->iterWrapProto : rt->iterHelperProto);
  auto* h = attachNative<JSIterHelper, NK_ITER_HELPER>(o);
  h->iter = iter;
  h->next = roots[2];
  h->fn = fn;
  h->count = count;
  h->kind = kind;
  JSRuntime::wbObj(o);
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, o);
}

// The next value of a helper that is Running, see iterHelperStep()
JSVal iterHelperBody(JSRuntime* rt, JSVal self, JSIterHelper* h) {
  JSVal v = JS_UNDEF;
  GcFrame gf{rt->gcTop, &v, 1};
  rt->gcTop = &gf;
  const auto step = [&] { return (v = iterStepValue(rt, h->iter, h->next)) != JS_RET_SENTINEL; };
  const auto callback = [&] {
    JSVal res = JS_UNDEF;
    closingOnError(rt, h->iter, [&] {
      const JSVal args[2] = {v, fromNum(h->count++)};
      res = rt->call(h->fn, JS_UNDEF, args, 2);
    });
    return res;
  };
  const auto setInner = [&](JSVal it) {
    v = it;
    const JSVal next = rt->getProp(it, rt->propNext);
    h->inner = it;
    h->innerNext = next;
    JSRuntime::wbObj(asPtr<JSObject>(self));
  };
  switch (h->kind) {
  case JSIterHelper::Map:
    if (step())
      v = callback();
    break;
  case JSIterHelper::Filter:
    while (step() && !isTruthy(callback())) {
    }
    break;
  case JSIterHelper::Take:
    if (h->count <= 0.0) {
      rt->closeIterator(h->iter, false);
      v = JS_RET_SENTINEL;
      break;
    }
    h->count--;
    step();
    break;
  case JSIterHelper::Drop:
    while (h->count > 0.0) {
      h->count--;
      if ((v = iterStepValue(rt, h->iter, h->next, false)) == JS_RET_SENTINEL)
        break;
    }
    if (v != JS_RET_SENTINEL)
      step();
    break;
  case JSIterHelper::FlatMap:
    for (;;) {
      if (h->inner != JS_UNDEF) {
        closingOnError(rt, h->iter, [&] { v = iterStepValue(rt, h->inner, h->innerNext); });
        if (v != JS_RET_SENTINEL)
          break;
        h->inner = h->innerNext = JS_UNDEF;
      }
      if (!step())
        break;
      v = callback();
      closingOnError(rt, h->iter, [&] { setInner(getIteratorFlattenable(rt, v, false, "Iterator.prototype.flatMap")); });
    }
    break;
  case JSIterHelper::Concat:
    for (;;) {
      if (h->inner != JS_UNDEF) {
        if ((v = iterStepValue(rt, h->inner, h->innerNext)) != JS_RET_SENTINEL)
          break;
        h->inner = h->innerNext = JS_UNDEF;
      }
      const JSArray* const items = asPtr<JSArray>(h->fn);  // each iterable and its method
      const u32 at = (u32)h->count;
      if (at >= items->len) {
        v = JS_RET_SENTINEL;
        break;
      }
      h->count += 2.0;
      const JSVal it = rt->call(items->data[at + 1], items->data[at], nullptr, 0);
      if (!isObjectLike(it))
        rt->throwNotIterable(it);
      setInner(it);
    }
    break;
  case JSIterHelper::Wrap:
    step();
    break;
  }
  rt->gcTop = gf.prev;
  return v;
}

JSVal natIterHelperReturn(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSIterHelper* const h = iterHelperThis(rt, th, false, "return");
  if (h->state == JSIterHelper::Start) {
    h->state = JSIterHelper::Done;
    if (h->kind != JSIterHelper::Concat)
      rt->closeIterator(h->iter, false);
  } else if (h->state != JSIterHelper::Done) {
    runIterHelper(rt, th, h, [&] {
      if (h->kind == JSIterHelper::Concat) {
        rt->closeIterator(h->inner, false);
        return JSIterHelper::Done;
      }
      if (h->inner != JS_UNDEF)
        closingOnError(rt, h->iter, [&] { rt->closeIterator(h->inner, false); });
      rt->closeIterator(h->iter, false);
      return JSIterHelper::Done;
    });
  }
  return rt->makeIterResult(JS_UNDEF, true);
}

JSVal natAsyncIterDispose(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal roots[2] = {JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  const JSVal failed = rejectedBy(rt, [&] {
    const JSVal fn = iterReturnMethod(rt, th);
    if (!isNullish(fn))
      roots[0] = rt->call(fn, th, nullptr, 0);
    roots[0] = natPromiseResolve(rt, fromPtr(TAG_FUNC, rt->promiseCtor), roots, 1);
  });
  if (failed == JS_UNDEF) {
    roots[1] = fromPtr(TAG_FUNC, rt->newClosure(nullptr, [](JSRuntime*, JSVal, const JSVal*, u32) -> JSVal { return JS_UNDEF; }));
    roots[0] = rt->promiseThen(asPtr<JSObject>(roots[0]), roots[1], JS_UNDEF);
  }
  rt->gcTop = gf.prev;
  return failed == JS_UNDEF ? roots[0] : failed;
}

// SetterThatIgnoresPrototypeProperties (ECMA-262 27.1.4.1)
JSVal setBelowIterProto(JSRuntime* rt, JSVal th, u32 pid, JSVal v) {
  if (!isObjectLike(th))
    rt->throwTypeError("A setter of Iterator.prototype called on non-object");
  if (th == fromPtr(TAG_OBJ, rt->iterProto))
    rt->throwTypeError("Cannot assign to read only property '" + rt->propKeyText(pid) + "' of Iterator.prototype");
  JSVal roots[5] = {th, rt->propKeyToVal(pid), JS_UNDEF, v, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  if (hasOwnVal(rt, th, roots[1])) {
    rt->setProp(th, pid, v, nullptr, true);
  } else {
    JSObject* d = rt->newObject(0, rt->objProto);
    roots[2] = fromPtr(TAG_OBJ, d);
    rt->setObjProp(d, rt->propValue, v);
    for (const char* attr : {"writable", "enumerable", "configurable"})
      rt->setObjProp(d, rt->internProp(attr), JS_TRUE);
    natObjectDefineProperty(rt, JS_UNDEF, roots, 3);
  }
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

JSVal natIteratorConcat(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal items = fromPtr(TAG_ARR, rt->newArray(0));
  GcFrame gf{rt->gcTop, &items, 1};
  rt->gcTop = &gf;
  for (u32 i = 0; i < n; i++) {
    if (!isObjectLike(a[i]))
      rt->throwTypeError("Iterator.concat called on non-object");
    const JSVal method = rt->getProp(a[i], rt->propSymIterator);
    if (!rt->isCallable(method))
      rt->throwNotIterable(a[i]);
    rt->arrAppend(asPtr<JSArray>(items), a[i]);
    rt->arrAppend(asPtr<JSArray>(items), method);
  }
  const JSVal res = makeIterHelper(rt, JSIterHelper::Concat, JS_UNDEF, items, 0.0);
  rt->gcTop = gf.prev;
  return res;
}

JSVal natIterFind(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal found = JS_UNDEF;
  GcFrame gf{rt->gcTop, &found, 1};
  rt->gcTop = &gf;
  forEachStep(rt, th, iterCallback(rt, th, a, n, "find"), [&](JSVal res, JSVal v) {
    const bool is = isTruthy(res);
    if (is)
      found = v;
    return is;
  });
  rt->gcTop = gf.prev;
  return found;
}

JSVal natIterReduce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal roots[5] = {th, iterCallback(rt, th, a, n, "reduce"), JS_UNDEF, JS_UNDEF, JS_UNDEF};  // next, what it has so far, value
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  roots[2] = rt->getProp(th, rt->propNext);
  roots[3] = n >= 2 ? a[1] : iterStepValue(rt, th, roots[2]);
  if (roots[3] == JS_RET_SENTINEL)
    rt->throwTypeError("Reduce of a done iterator with no initial value");
  for (double idx = n >= 2 ? 0.0 : 1.0; (roots[4] = iterStepValue(rt, th, roots[2])) != JS_RET_SENTINEL; idx++)
    closingOnError(rt, th, [&] {
      const JSVal args[3] = {roots[3], roots[4], fromNum(idx)};
      roots[3] = rt->call(roots[1], JS_UNDEF, args, 3);
    });
  rt->gcTop = gf.prev;
  return roots[3];
}

// --- ES2026 DisposableStack & AsyncDisposableStack ---

JSVal dispUseImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isAsync) {
  auto* ds = requireDispStack(rt, th, isAsync);
  if (ds->disposed)
    rt->throwRefError("DisposableStack has already been disposed");
  JSVal val = n > 0 ? a[0] : JS_UNDEF;
  if (isNullish(val))
    return val;
  if (!isObjectLike(val))
    rt->throwTypeError("Value is not disposable");
  JSVal fn = JS_UNDEF;
  bool isAsyncFn = false;
  if (isAsync) {
    fn = rt->getProp(val, rt->propSymAsyncDispose);
    if (!isNullish(fn))
      isAsyncFn = true;
    else
      fn = rt->getProp(val, rt->propSymDispose);
  } else {
    fn = rt->getProp(val, rt->propSymDispose);
  }
  if (!rt->isCallable(fn))
    rt->throwTypeError("Object does not have a dispose method");
  ds->stack.push_back(JSDisposableStack::Entry{val, fn, false, isAsyncFn});
  JSRuntime::wbObj(asPtr<JSObject>(th));
  return val;
}

void disposeSyncStack(JSRuntime* rt, JSVal th, bool initHasErr, JSVal initErr) {
  auto* ds = requireDispStack(rt, th, false);
  JSVal roots[2] = {th, initErr};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  volatile bool hasErr = initHasErr;
  volatile JSVal curErr = initErr;
  if (!ds->disposed) {
    ds->disposed = true;
    const auto& items = ds->stack;  // as long as they are there, a collection finds them; nothing is added any more
    for (volatile size_t i = items.size(); i > 0;) {
      i = i - 1;
      const auto& e = items[i];
      ErrFrame ef;
      rt->pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        if (e.hasArg)
          rt->call(e.fn, JS_UNDEF, &e.val, 1);
        else
          rt->call(e.fn, e.val, nullptr, 0);
        rt->errTop = ef.prev;
      } else {
        rt->errTop = ef.prev;
        if (rt->execTimedOut) {
          rt->gcTop = gf.prev;
          rt->throwVal(rt->thrownVal);
        }
        JSVal ne = rt->thrownVal;
        JSVal nextErr = hasErr ? makeSuppressedErr(rt, ne, curErr) : ne;
        curErr = nextErr;
        roots[1] = nextErr;
        hasErr = true;
      }
    }
    ds->stack.clear();
  }
  rt->gcTop = gf.prev;
  if (hasErr)
    rt->throwVal(curErr);
}

void asyncDispPump(JSRuntime* rt, JSObject* outP, JSArray* items, u32 initIdx, bool initHasErr, JSVal initErr) {
  JSVal roots[3] = {fromPtr(TAG_OBJ, outP), fromPtr(TAG_ARR, items), initErr};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  volatile u32 idx = initIdx;
  volatile bool hasErr = initHasErr;
  volatile JSVal curErr = initErr;
  while (idx > 0) {
    idx = idx - 1;
    JSArray* rec = asPtr<JSArray>(items->data[idx]);
    JSVal val = rec->data[0], fn = rec->data[1];
    bool hasArg = rec->data[2] == JS_TRUE;
    ErrFrame ef;
    rt->pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      JSVal r = hasArg ? rt->call(fn, JS_UNDEF, &val, 1) : rt->call(fn, val, nullptr, 0);
      rt->errTop = ef.prev;
      JSVal pr = natPromiseResolve(rt, JS_UNDEF, &r, 1);
      JSClosure* onF = rt->newClosure(nullptr, natAsyncDispOk, 5);
      JSClosure* onR = rt->newClosure(nullptr, natAsyncDispRej, 5);
      Upval* u0 = rt->newUpval(roots[0]);
      Upval* u1 = rt->newUpval(roots[1]);
      Upval* u2 = rt->newUpval(fromNum((double)idx));
      Upval* u3 = rt->newUpval(hasErr ? JS_TRUE : JS_FALSE);
      Upval* u4 = rt->newUpval(roots[2]);
      onF->upvals[0] = onR->upvals[0] = u0;
      onF->upvals[1] = onR->upvals[1] = u1;
      onF->upvals[2] = onR->upvals[2] = u2;
      onF->upvals[3] = onR->upvals[3] = u3;
      onF->upvals[4] = onR->upvals[4] = u4;
      JSVal r2[3] = {pr, fromPtr(TAG_FUNC, onF), fromPtr(TAG_FUNC, onR)};
      GcFrame gf2{rt->gcTop, r2, 3};
      rt->gcTop = &gf2;
      rt->promiseThen(asPtr<JSObject>(r2[0]), r2[1], r2[2]);
      rt->gcTop = gf.prev;
      return;
    } else {
      rt->errTop = ef.prev;
      JSVal ne = rt->thrownVal;
      JSVal nextErr = hasErr ? makeSuppressedErr(rt, ne, curErr) : ne;
      curErr = nextErr;
      roots[2] = nextErr;
      hasErr = true;
    }
  }
  if (hasErr)
    rt->rejectPromise(outP, roots[2]);
  else
    rt->resolvePromise(outP, JS_UNDEF);
  rt->gcTop = gf.prev;
}

JSVal disposeAsyncStackImpl(JSRuntime* rt, JSVal th, bool hasPrevErr, JSVal prevErr) {
  auto* ds = requireDispStack(rt, th, true);
  JSObject* outP = rt->newPromise();
  JSVal pv = fromPtr(TAG_OBJ, outP);
  JSVal roots[3] = {th, pv, prevErr};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  if (ds->disposed) {
    if (hasPrevErr)
      rt->rejectPromise(outP, prevErr);
    else
      rt->resolvePromise(outP, JS_UNDEF);
    rt->gcTop = gf.prev;
    return pv;
  }
  ds->disposed = true;
  const auto& raw = ds->stack;  // as long as they are there, a collection finds them
  JSArray* arr = rt->newArray((u32)raw.size());
  JSVal av = fromPtr(TAG_ARR, arr);
  GcFrame gf2{rt->gcTop, &av, 1};
  rt->gcTop = &gf2;
  for (u32 i = 0; i < (u32)raw.size(); i++) {
    JSArray* rec = rt->newArray(3);
    rec->data[0] = raw[i].val;
    rec->data[1] = raw[i].fn;
    rec->data[2] = raw[i].hasArg ? JS_TRUE : JS_FALSE;
    arr->data[i] = fromPtr(TAG_ARR, rec);
    JSRuntime::wbArr(arr);
  }
  ds->stack.clear();
  asyncDispPump(rt, outP, arr, arr->len, hasPrevErr, prevErr);
  rt->gcTop = gf.prev;
  return pv;
}
