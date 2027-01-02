// rivr - JavaScript regular expressions and JSON
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- RegExp ---

void destroyNativeObj(JSObject& o) {
  if (!(o.flags & OBJ_NATIVE) || !o.nativeData)
    return;
  switch ((NativeKind)o.nativeKind) {
  case NK_MAP: delete static_cast<JSMap*>(o.nativeData); break;
  case NK_SET: delete static_cast<JSSet*>(o.nativeData); break;
  case NK_WEAKMAP: delete static_cast<JSWeakMap*>(o.nativeData); break;
  case NK_WEAKSET: delete static_cast<JSWeakSet*>(o.nativeData); break;
  case NK_ARRAYBUFFER: {
    auto* ab = static_cast<JSArrayBuffer*>(o.nativeData);
    if (!ab->external)
      std::free(ab->data);
    for (JSDataView* d = ab->dataViews; d; d = d->next)
      d->buffer = nullptr;
    if (auto* in = ab->hostSized)
      in->erase(std::remove(in->begin(), in->end(), ab), in->end());
    delete ab;
    break;
  }
  case NK_DATAVIEW: {
    auto* dv = static_cast<JSDataView*>(o.nativeData);
    dv->unlink();
    delete dv;
    break;
  }
  case NK_PROXY: delete static_cast<JSProxy*>(o.nativeData); break;
  case NK_DATE: delete static_cast<JSDate*>(o.nativeData); break;
  case NK_URL: delete static_cast<JSUrl*>(o.nativeData); break;
  case NK_URL_PARAMS: delete static_cast<JSUrlParams*>(o.nativeData); break;
  case NK_TEXT_ENCODER: delete static_cast<JSTextEncoder*>(o.nativeData); break;
  case NK_TEXT_DECODER: delete static_cast<JSTextDecoder*>(o.nativeData); break;
  case NK_WEAKREF: delete static_cast<JSWeakRef*>(o.nativeData); break;
  case NK_FINALIZATION_REG: delete static_cast<JSFinalizationReg*>(o.nativeData); break;
  case NK_DISPOSABLE_STACK: delete static_cast<JSDisposableStack*>(o.nativeData); break;
  case NK_ITER_STATE: delete static_cast<JSIterState*>(o.nativeData); break;
  case NK_ITER_HELPER: delete static_cast<JSIterHelper*>(o.nativeData); break;
  case NK_TEMPORAL: delete static_cast<JSTemporal*>(o.nativeData); break;
  case NK_EVENT_EMITTER: delete static_cast<JSEventEmitter*>(o.nativeData); break;
  case NK_EVENT_TARGET: delete static_cast<JSEventTarget*>(o.nativeData); break;
  case NK_ABORT_SIGNAL: delete static_cast<JSAbortSignal*>(o.nativeData); break;
  case NK_HASH: delete static_cast<JSHash*>(o.nativeData); break;
  case NK_HMAC: delete static_cast<JSHmac*>(o.nativeData); break;
  case NK_INTL_NUM: delete static_cast<JSIntlNumFmt*>(o.nativeData); break;
  case NK_INTL_DT: delete static_cast<JSIntlDateFmt*>(o.nativeData); break;
  case NK_INTL_COL: delete static_cast<JSIntlCollator*>(o.nativeData); break;
  case NK_INTL_PLUR: delete static_cast<JSIntlPluralRules*>(o.nativeData); break;
  case NK_INTL_LIST: delete static_cast<JSIntlListFmt*>(o.nativeData); break;
  case NK_INTL_RTF: delete static_cast<JSIntlRelTimeFmt*>(o.nativeData); break;
  case NK_INTL_SEG: delete static_cast<JSIntlSegmenter*>(o.nativeData); break;
  case NK_INTL_SEGMENTS: delete static_cast<JSIntlSegments*>(o.nativeData); break;
  case NK_INTL_DISP: delete static_cast<JSIntlDisplayNames*>(o.nativeData); break;
  case NK_INTL_DUR: delete static_cast<JSIntlDurationFmt*>(o.nativeData); break;
  case NK_INTL_LOCALE: delete static_cast<JSIntlLocale*>(o.nativeData); break;
  case NK_PRIM_BOX: delete static_cast<JSPrimBox*>(o.nativeData); break;
  case NK_ARGS: delete static_cast<JSMappedArgs*>(o.nativeData); break;
#ifdef RIVR_JS_WASM
  case NK_WASM_MODULE:
  case NK_WASM_INSTANCE:
  case NK_WASM_MEMORY:
  case NK_WASM_TABLE:
  case NK_WASM_GLOBAL:
  case NK_WASM_FUNC:
  case NK_WASM_TAG:
  case NK_WASM_EXCEPTION:
    destroyWasmNativeObj(o);
    break;
#endif
  case NK_JSON_SOURCE: delete static_cast<JSJsonSource*>(o.nativeData); break;
  default: break;
  }
  o.nativeData = nullptr;
  o.nativeKind = NK_NONE;
}

void buildRegExp(JSRuntime* rt, ReEngine& eng) {
  if (!rt->stackHas(16 * 1024))
    rt->throwRangeError("Maximum call stack size exceeded");
  eng.build();
  rt->allocBytes += eng.memSize();
}

JSVal makeRegExpObj(JSRuntime* rt, const std::string& pat, const std::string& flags) {
  ReFlagSet fl;
  if (std::string e = fl.read(flags); !e.empty())
    rt->throwSyntaxError(std::move(e));
  const auto& [g, ic, ml, da, st, hi, u, v] = fl;
  if (rt->reCache.empty())
    rt->reCache.resize(JSRuntime::RE_CACHE_SIZE);
  size_t mask = JSRuntime::RE_CACHE_SIZE - 1u;
  size_t ch = (vmHashBytes(pat.data(), pat.size()) ^ (vmHashBytes(flags.data(), flags.size()) * 16777619u)) & mask;
  std::shared_ptr<ReEngine> eng;
  size_t emptySlot = SIZE_MAX;
  for (size_t k = 0; k < 8; k++) {
    size_t idx = (ch + k) & mask;
    if (rt->reCache[idx].eng && rt->reCache[idx].pat == pat && rt->reCache[idx].flags == flags) {
      eng = rt->reCache[idx].eng;
      break;
    }
    if (!rt->reCache[idx].eng && emptySlot == SIZE_MAX)
      emptySlot = idx;
  }
  if (!eng) {
    if (!rt->stackHas(16 * 1024))
      rt->throwRangeError("Maximum call stack size exceeded");
    eng = std::make_shared<ReEngine>();
    eng->compile(pat, {ic, ml, da}, u, v);
    if (!eng->error.empty()) {
      std::string errMsg = std::move(eng->error);
      eng.reset();
      rt->throwSyntaxError(std::move(errMsg));
    }
    size_t dst = (emptySlot != SIZE_MAX) ? emptySlot : ((ch + (++rt->reEvictCtr & 7u)) & mask);
    rt->reCache[dst].pat = pat;
    rt->reCache[dst].flags = flags;
    rt->reCache[dst].eng = eng;
  }
  JSObject* o = rt->newObject(0, rt->reProto);
  JSRegExp* re = rt->attachRecord<JSRegExp, NK_REGEXP>(o);
  JSRegExp::Own& own = re->ownText();
  own.pattern.assign(pat.data(), pat.size());
  own.flags.assign(flags.data(), flags.size());
  re->global = g;
  re->icase = ic;
  re->multiline = ml;
  re->dotAll = da;
  re->sticky = st;
  re->hasIndices = hi;
  re->unicode = u;
  re->unicodeSets = v;
  own.compiled = std::move(eng);
  return fromPtr(TAG_OBJ, o);
}

// The text for a pattern: without /u and /v one of UTF-16 units, where the characters beyond U+FFFF are in two halves
JSRuntime::MatchText& JSRuntime::findMatchText(const JSString* str, bool units) {
  const std::string_view sv = strView(str);
  const MatchText* whole = nullptr;
  for (MatchText& t : matchTexts) {
    if (t.str != str || t.orig != sv.data() || t.origLen != sv.size())
      continue;
    if (t.split == (units && t.wide))
      return t;
    if (!t.split)
      whole = &t;
  }
  const bool split = whole != nullptr;
  bool valid = !whole || whole->valid, wide = split;
  // Small texts come and go in places of their own, so that they do not push out a long one
  const bool small = sv.size() < 1024;
  constexpr size_t kPlaces = std::tuple_size_v<decltype(matchTexts)> / 2;
  MatchText& t = matchTexts[matchTextTurn[small]++ % kPlaces + (small ? kPlaces : 0)];
  t.str = nullptr;
  t.index.reset();
  t.lastUnit = t.lastByte = 0;
  if (split) {
    t.own = vmSplitSurrogates(sv);
  } else {
    const u8 *p = (const u8*)sv.data(), *end = p + sv.size();
    while (p < end) {
      for (uint64_t w; end - p >= 8 && (memcpy(&w, p, 8), !(w & 0x8080808080808080ULL));)
        p += 8;
      while (p < end && *p < 128)
        p++;
      if (p == end)
        break;
      const char* q = (const char*)p;
      const u32 c = utf8::take_wtf(q, (const char*)end);
      valid &= c != utf8::kInvalid;
      wide |= c > 0xffff && c != utf8::kInvalid;
      p = (const u8*)q;
    }
  }
  t.orig = sv.data();
  t.origLen = sv.size();
  t.split = split;
  t.valid = valid;
  t.wide = wide;
  t.text = split ? std::string_view(t.own) : sv;
  t.str = str;
  return units && !split && wide ? findMatchText(str, true) : t;
}

const ReHost reHostOf(JSRuntime* rt) {
  return {rt, [](void* ctx, bool full) {
            if (full)
              ((JSRuntime*)ctx)->throwRangeError("Maximum call stack size exceeded");
            ((JSRuntime*)ctx)->checkExecDeadlineSlow();
          },
          [](void* ctx, std::shared_ptr<const ReEngine> eng, bool wide) {
            auto job = std::make_unique<VmAsyncJob>();
            job->prio = 1;
            job->run = [eng = std::move(eng), wide](Target&) { eng->makeCode(wide); };
            return ((JSRuntime*)ctx)->asyncJit.enqueue(std::move(job));
          }};
}

JSVal ReRun::sub(int32_t from, int32_t to) {
  if (from < 0)
    return JS_UNDEF;
  if (ascii) {
    if (from == 0 && (size_t)to == s.size())
      return fromPtr(TAG_STR, str);
    return fromPtr(TAG_STR, rt->partOf(str, (u32)from, (u32)(to - from)));
  }
  const JSRuntime::MatchText& t = text();
  s = t.text;
  if (from == 0 && (size_t)to == s.size())
    return fromPtr(TAG_STR, str);
  // A collection may take the text of units away
  return fromPtr(TAG_STR, t.split ? rt->newString(std::string(s.substr((size_t)from, (size_t)(to - from))))
                                  : rt->newString(s.substr((size_t)from, (size_t)(to - from))));
}

JSVal makeMatchArray(JSRuntime* rt, const JSRegExp& re, ReRun& run, JSVal inputStrV) {
  const u32 ngrps = run.ngrps;
  const int32_t* grps = run.grps;
  const std::string_view s = run.s;
  const bool hasNamedGrps = !run.eng.uniqueGroupNames.empty();
  const size_t slen = s.size();
  if (run.ascii && !hasNamedGrps && !re.hasIndices &&
      ngrps <= SmallArrDataPool::kMaxCap && rt->arrBump < rt->arrEnd &&
      rt->strBump + ngrps <= rt->strEnd) {
    bool allShort = true;
    for (u32 i = 0; i < ngrps; i++) {
      int gs = grps[i * 2], ge = grps[i * 2 + 1];
      if (gs >= 0 && (u32)(ge - gs) > STR_INLINE_MAX && !(gs == 0 && (size_t)ge == slen)) {
        allShort = false;
        break;
      }
    }
    if (allShort && rt->curRealm < rt->arrRealms) {
      JSArray* arr = rt->arrBump++;
      if (ngrps <= ARR_INLINE_CAP) {
        arr->data = arr->inlineData;
        arr->cap = ARR_INLINE_CAP;
        arr->flags = GC_LIVE | rt->realmBits() | ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT | ARR_RE_MATCH;
      } else {
        u32 acap = 0;
        JSVal* mem = rt->buffer([&] { return rt->arrDataPool.alloc(ngrps, acap); });
        arr->data = mem;
        arr->cap = acap;
        arr->flags = GC_LIVE | rt->realmBits() | ARR_POOLED_DATA | ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT | ARR_RE_MATCH;
        ArraySlabPool::markDirty(arr);
      }
      arr->len = ngrps;
      arr->reInput = asPtr<JSString>(inputStrV);
      arr->holeCount = (u32)grps[0];
      static constexpr uint64_t kZero[3] = {0, 0, 0};
      for (u32 i = 0; i < ngrps; i++) {
        int gs = grps[i * 2], ge = grps[i * 2 + 1];
        if (gs < 0)
          arr->data[i] = JS_UNDEF;
        else if (gs == ge && rt->emptyStr)
          arr->data[i] = fromPtr(TAG_STR, rt->emptyStr);
        else if (gs == 0 && (size_t)ge == slen)
          arr->data[i] = inputStrV;
        else if (i > 0 && gs == grps[(i - 1) * 2] && ge == grps[(i - 1) * 2 + 1])
          arr->data[i] = arr->data[i - 1];
        else if (i > 0 && gs == grps[0] && ge == grps[1])
          arr->data[i] = arr->data[0];
        else if (ge - gs == 1 && (uint8_t)s[(size_t)gs] < 128 && rt->asciiStrs[(uint8_t)s[(size_t)gs]])
          arr->data[i] = fromPtr(TAG_STR, rt->asciiStrs[(uint8_t)s[(size_t)gs]]);
        else {
          u32 gl = (u32)(ge - gs);
          JSString* st = rt->strBump++;
          std::memcpy(st->inlineBuf, kZero, sizeof(kZero));
          st->data = st->inlineBuf;
          std::memcpy(st->inlineBuf, s.data() + gs, gl);
          st->len = gl;
          st->hash = 0;
          st->flags = GC_LIVE | STR_ASCII;
          st->cachedPid = ~0u;
          arr->data[i] = fromPtr(TAG_STR, st);
        }
      }
      ArraySlabPool::markDirty(arr);
      return fromPtr(TAG_ARR, arr);
    }
  }
  JSArray* arr = rt->newArray(ngrps, true);
  JSVal roots[3] = {fromPtr(TAG_ARR, arr), inputStrV, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  for (u32 i = 0; i < ngrps; i++) {
    const int gs = grps[i * 2], ge = grps[i * 2 + 1];
    if (i > 0 && gs >= 0 && gs == grps[(i - 1) * 2] && ge == grps[(i - 1) * 2 + 1])
      arr->data[i] = arr->data[i - 1];
    else if (i > 0 && gs >= 0 && gs == grps[0] && ge == grps[1])
      arr->data[i] = arr->data[0];
    else
      arr->data[i] = run.group(i);
    JSRuntime::wbArr(arr);
  }
  const size_t index = run.unitOf((size_t)grps[0]);
  if (!hasNamedGrps && !re.hasIndices) {
    arr->flags |= ARR_HAS_HEAP | ARR_HAS_NON_NUM | ARR_HAS_NON_INT | ARR_RE_MATCH;
    arr->reInput = asPtr<JSString>(roots[1]);
    arr->holeCount = (u32)index;
    ArraySlabPool::markDirty(arr);
    JSRuntime::wbArr(arr);
    rt->gcTop = gf.prev;
    return roots[0];
  }
  roots[2] = makeGroupsObj(rt, run.eng, [&](u32 i) { return grps[i * 2]; }, [&](u32 i) { return run.group(i); });
  JSObject* po = rt->newObject(rt->matchPropsShapeId, nullptr);
  po->proto = nullptr;
  po->slots[0] = fromNum((double)index);
  po->slots[1] = roots[1];
  po->slots[2] = roots[2];
  arr->propsObj = po;
  arr->flags |= ARR_HAS_PROPS;
  ArraySlabPool::markDirty(arr);
  JSRuntime::wbArr(arr);
  if (re.hasIndices) {
    auto pair = [&](u32 i) {
      JSArray* p = rt->newArray(2);
      p->data[0] = fromNum((double)run.unitOf((size_t)grps[i * 2]));
      p->data[1] = fromNum((double)run.unitOf((size_t)grps[i * 2 + 1]));
      return fromPtr(TAG_ARR, p);
    };
    JSArray* ind = rt->newArray(ngrps);
    JSVal keep[2] = {fromPtr(TAG_ARR, ind), JS_UNDEF};
    GcFrame gf2{rt->gcTop, keep, 2};
    rt->gcTop = &gf2;
    for (u32 i = 0; i < ngrps; i++) {
      ind->data[i] = grps[i * 2] < 0 ? JS_UNDEF : pair(i);
      JSRuntime::wbArr(ind);
    }
    keep[1] = makeGroupsObj(rt, run.eng, [&](u32 i) { return grps[i * 2]; }, [&](u32 i) { return ind->data[i]; });
    js_def_accessor(rt, keep[0], rt->propGroups, keep[1], 3);
    js_def_accessor(rt, roots[0], rt->propIndices, keep[0], 3);
  }
  rt->gcTop = gf.prev;
  return roots[0];
}

JSVal natRegExpEscape(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("RegExp.escape requires a string argument");
  std::string_view s = strView(asPtr<JSString>(a[0]));
  std::string out;
  out.reserve(s.size() * 2);
  auto appendHex = [&](uint32_t cp) {
    char buf[16];
    snprintf(buf, sizeof buf, cp <= 0xff ? "\\x%02x" : "\\u%04x", cp);
    out += buf;
  };
  size_t i = 0;
  bool first = true;
  while (i < s.size()) {
    uint32_t cp = 0;
    size_t prev = i;
    cp = vmTakeChar(s, i);
    if (first && ((cp >= '0' && cp <= '9') || (cp >= 'a' && cp <= 'z') || (cp >= 'A' && cp <= 'Z'))) {
      appendHex(cp);
    } else if (cp == '^' || cp == '$' || cp == '\\' || cp == '.' || cp == '*' || cp == '+' || cp == '?' ||
               cp == '(' || cp == ')' || cp == '[' || cp == ']' || cp == '{' || cp == '}' || cp == '|' || cp == '/') {
      out.push_back('\\');
      out.push_back((char)cp);
    } else if (cp == '\t')
      out += "\\t";
    else if (cp == '\n')
      out += "\\n";
    else if (cp == '\v')
      out += "\\v";
    else if (cp == '\f')
      out += "\\f";
    else if (cp == '\r')
      out += "\\r";
    else if (cp == ',' || cp == '-' || cp == '=' || cp == '<' || cp == '>' || cp == '#' || cp == '&' ||
             cp == '!' || cp == '%' || cp == ':' || cp == ';' || cp == '@' || cp == '~' || cp == '\'' ||
             cp == '`' || cp == '"' || cp == ' ' || isWideSpace(cp) || (cp >= 0xd800 && cp <= 0xdfff)) {
      appendHex(cp);
    } else {
      out.append(s.data() + prev, i - prev);
    }
    first = false;
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

// ECMA-262 22.2.6.13.1 EscapeRegExpPattern
std::string reSourceText(const std::string& p) {
  if (p.empty())
    return "(?:)";
  if (p.find_first_of("/\n\r\xe2") == p.npos)
    return p;
  std::string out;
  out.reserve(p.size() + 8);
  bool inClass = false;
  for (size_t i = 0; i < p.size(); i++) {
    const bool escaped = p[i] == '\\' && i + 1 < p.size();
    i += escaped;
    const bool separator = p.compare(i, 2, "\xe2\x80") == 0 && i + 2 < p.size() && (p[i + 2] == '\xa8' || p[i + 2] == '\xa9');
    if (p[i] == '\n' || p[i] == '\r') {
      out += p[i] == '\n' ? "\\n" : "\\r";
    } else if (separator) {
      out += p[i += 2] == '\xa8' ? "\\u2028" : "\\u2029";
    } else {
      if (escaped || (p[i] == '/' && !inClass))
        out += '\\';
      else if (p[i] == '[' || p[i] == ']')
        inClass = p[i] == '[';
      out += p[i];
    }
  }
  return out;
}

bool findDefaultReFlags(JSRuntime* rt) {
  static constexpr std::pair<const char*, JSNativeFn> kGetters[] = {
      {"flags", natReGetFlags}, {"hasIndices", natReFlag<&JSRegExp::hasIndices>}, {"global", natReFlag<&JSRegExp::global>},
      {"ignoreCase", natReFlag<&JSRegExp::icase>}, {"multiline", natReFlag<&JSRegExp::multiline>}, {"dotAll", natReFlag<&JSRegExp::dotAll>},
      {"unicode", natReFlag<&JSRegExp::unicode>}, {"unicodeSets", natReFlag<&JSRegExp::unicodeSets>}, {"sticky", natReFlag<&JSRegExp::sticky>}};
  rt->reFlagFns.isDefault = std::all_of(std::begin(kGetters), std::end(kGetters), [&](const auto& g) {
    JSVal proxy;
    const Accessor* acc = rt->accessorOf(fromPtr(TAG_OBJ, rt->reProto), rt->internProp(g.first), proxy);
    return acc && isTag(acc->getter, TAG_FUNC) && asPtr<JSClosure>(acc->getter)->native == g.second;
  });
  rt->reFlagFns.epoch = rt->protoEpoch;
  return rt->reFlagFns.isDefault;
}

JSVal natRegExpCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return constructRegExp(rt, JS_UNDEF, a, n); }

// ECMA-262 22.2.4.1; newTarget is undefined in a call
JSVal constructRegExp(JSRuntime* rt, JSVal newTarget, const JSVal* a, u32 n) {
  JSVal roots[4] = {n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, newTarget, fromPtr(TAG_OBJ, rt->reProto)};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  const bool isRe = isRegExpArg(rt, roots[0]);
  const auto findProto = [&] {
    if (roots[2] != JS_UNDEF && roots[2] != fromPtr(TAG_FUNC, rt->reCtor))
      roots[3] = rt->protoOfNewTarget(roots[2], roots[3]);
  };
  if (isRe && roots[2] == JS_UNDEF && roots[1] == JS_UNDEF && rt->getProp(roots[0], rt->propConstructor) == fromPtr(TAG_FUNC, rt->reCtor)) {
    rt->gcTop = gf.prev;
    return roots[0];
  }
  OnFrame<std::string> pat(rt), fl(rt);
  if (const auto* src = asNativeVal<JSRegExp, NK_REGEXP>(roots[0])) {
    pat = src->patStr();
    if (roots[1] == JS_UNDEF)
      fl = src->flagsStr();
    findProto();
  } else {
    if (isRe) {
      const JSVal like = roots[0];
      JSVal hold = like;
      GcFrame gfL{rt->gcTop, &hold, 1};
      rt->gcTop = &gfL;
      roots[0] = rt->getProp(like, rt->internProp("source"));
      if (roots[1] == JS_UNDEF)
        roots[1] = rt->getProp(like, rt->internProp("flags"));
      rt->gcTop = gfL.prev;
    }
    findProto();
    if (roots[0] != JS_UNDEF)
      pat = rt->toText(roots[0]);
  }
  if (roots[1] != JS_UNDEF)
    fl = rt->toText(roots[1]);
  const JSVal made = rt->giveProto(makeRegExpObj(rt, pat, fl), roots[3]);
  rt->gcTop = gf.prev;
  return made;
}

JSVal natReTest(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.test called on non-object");
  JSVal roots[3] = {th, n > 0 ? a[0] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  JSVal res;
  if (asNativeVal<JSRegExp, NK_REGEXP>(roots[0]) && isSimpleReObj(rt, roots[0]) && isDefaultReProtoFn(rt, rt->propExec, natReExec, rt->reExecFn))
    res = reBuiltinExec(rt, roots, JS_FALSE, [](const JSRegExp&, ReRun&) { return JS_TRUE; });
  else
    res = reExec(rt, roots[0], roots[1]) != JS_NULL ? JS_TRUE : JS_FALSE;
  rt->gcTop = gf.prev;
  return res;
}

[[gnu::noinline, gnu::cold]] JSVal natReCompile(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* re = asNativeVal<JSRegExp, NK_REGEXP>(th);
  if (!re)
    rt->throwTypeError("RegExp.prototype.compile called on incompatible receiver");
  std::string pat, fl;
  if (n > 0 && asNativeVal<JSRegExp, NK_REGEXP>(a[0])) {
    if (n > 1 && a[1] != JS_UNDEF)
      rt->throwTypeError("Cannot supply flags when constructing one RegExp from another");
    auto* src = asNativeVal<JSRegExp, NK_REGEXP>(a[0]);
    pat = src->patStr();
    fl = src->flagsStr();
  } else {
    pat = (n > 0 && a[0] != JS_UNDEF) ? rt->toText(a[0]) : "";
    fl = (n > 1 && a[1] != JS_UNDEF) ? rt->toText(a[1]) : "";
  }
  JSVal tmp = makeRegExpObj(rt, pat, fl);
  auto* tre = asNativeVal<JSRegExp, NK_REGEXP>(tmp);
  re->setFlags(&tre->global);
  re->litPat = re->litFlags = nullptr;
  re->rawCompiled = nullptr;
  re->own = std::move(tre->own);
  rt->setProp(th, rt->internProp("lastIndex"), fromNum(0.0), nullptr, true);
  return th;
}

[[gnu::noinline, gnu::cold]] JSVal natReGetFlags(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.flags getter called on non-object");
  static constexpr struct {
    const char* name;
    char ch;
  } kFl[] = {{"hasIndices", 'd'}, {"global", 'g'}, {"ignoreCase", 'i'}, {"multiline", 'm'}, {"dotAll", 's'}, {"unicode", 'u'}, {"unicodeSets", 'v'}, {"sticky", 'y'}};
  std::string fl;
  for (const auto& f : kFl)
    if (isTruthy(rt->getProp(th, rt->internProp(f.name))))
      fl += f.ch;
  return fromPtr(TAG_STR, rt->newString(fl));
}

JSVal natReSymMatch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.@@match called on non-object");
  JSVal roots[4] = {th, n > 0 ? a[0] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  JSVal res = JS_NULL;
  if (isPlainRe(rt, roots[0])) {
    JSRegExp* re = asNativeVal<JSRegExp, NK_REGEXP>(roots[0]);
    if (!re->global) {
      res = natReExec(rt, roots[0], &roots[1], 1);
    } else {
      ReRun run(rt, *re, roots[1]);
      size_t b = 0, e = 0;
      for (size_t pos = 0; pos <= run.s.size() && run.find(pos, re->sticky);) {
        if (roots[2] == JS_UNDEF)
          roots[2] = fromPtr(TAG_ARR, rt->newArray(0));
        b = run.start(), e = run.end();
        if (run.ngrps > 1)
          recordLegacyReMatch(run, b, e);
        rt->arrAppend(asPtr<JSArray>(roots[2]), run.group(0));
        pos = e > b ? e : run.step(e);
      }
      if (run.ngrps == 1 && roots[2] != JS_UNDEF)
        recordLegacyReMatch(run, b, e);
      re->lastIndex = 0;
      res = roots[2] == JS_UNDEF ? JS_NULL : roots[2];
    }
  } else if (const ReFlagBits fl = reFlagBits(rt, roots[0]); !fl.global) {
    res = reExec(rt, roots[0], roots[1]);
  } else {
    rt->setProp(roots[0], rt->propLastIndex, fromNum(0.0), nullptr, true);
    while ((roots[3] = reExec(rt, roots[0], roots[1])) != JS_NULL) {
      roots[3] = toStrVal(rt, rt->getElem(roots[3], fromNum(0.0)));
      if (roots[2] == JS_UNDEF)
        roots[2] = fromPtr(TAG_ARR, rt->newArray(0));
      rt->arrAppend(asPtr<JSArray>(roots[2]), roots[3]);
      if (asPtr<JSString>(roots[3])->len == 0)
        stepReLastIndex(rt, roots[0], roots[1], fl.uni);
    }
    res = roots[2] == JS_UNDEF ? JS_NULL : roots[2];
  }
  rt->gcTop = gf.prev;
  return res;
}

JSVal natStrMatch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("String.prototype.match called on null or undefined");
  if (n > 0 && isTag(th, TAG_STR) && isPlainRe(rt, a[0]) && isDefaultReProtoFn(rt, rt->propSymMatch, natReSymMatch, rt->reMatchFn))
    return natReSymMatch(rt, a[0], &th, 1);
  if (JSVal fn = stringDelegate(rt, a, n, rt->propSymMatch); fn != JS_UNDEF)
    return rt->call(fn, a[0], &th, 1);
  JSVal roots[2] = {toStrVal(rt, th), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  roots[1] = stringToRe(rt, a, n, "");
  JSVal res = rt->call(rt->getProp(roots[1], rt->propSymMatch), roots[1], &roots[0], 1);
  rt->gcTop = gf.prev;
  return res;
}

// next() of the iterator of matchAll; upvalues: expression (undefined at the end), string
JSVal natMatchAllNext(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSClosure* cl = rt->curNativeCl;
  JSVal roots[4] = {fromPtr(TAG_FUNC, cl), cl->upvals[0]->val, cl->upvals[1]->val, JS_UNDEF};
  if (roots[1] == JS_UNDEF)
    return rt->makeIterResult(JS_UNDEF, true);
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  const bool global = cl->upvals[2]->val == JS_TRUE, uni = cl->upvals[3]->val == JS_TRUE;
  roots[3] = reExec(rt, roots[1], roots[2]);
  if (roots[3] == JS_NULL || !global)
    cl->upvals[0]->val = JS_UNDEF;
  else if (rt->toString(rt->getElem(roots[3], fromNum(0.0))).empty())
    stepReLastIndex(rt, roots[1], roots[2], uni);
  JSVal res = roots[3] == JS_NULL ? rt->makeIterResult(JS_UNDEF, true) : rt->makeIterResult(roots[3], false);
  rt->gcTop = gf.prev;
  return res;
}

JSVal natReSymMatchAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.@@matchAll called on non-object");
  JSVal roots[5] = {th, n > 0 ? a[0] : JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  roots[3] = speciesCtor(rt, roots[0], rt->reCtor);
  roots[2] = toStrVal(rt, rt->getProp(roots[0], rt->internProp("flags")));
  const std::string_view fl = strView(asPtr<JSString>(roots[2]));
  const bool global = fl.find('g') != fl.npos, uni = fl.find_first_of("uv") != fl.npos;
  roots[2] = reSpeciesNew(rt, roots[3], roots[0], roots[2]);
  rt->setProp(roots[2], rt->propLastIndex, fromNum(toLengthNum(rt, rt->getProp(roots[0], rt->propLastIndex))), nullptr, true);
  JSObject* it = rt->newObject(0, rt->reStrIterProto);
  roots[3] = fromPtr(TAG_OBJ, it);
  JSClosure* nxt = rt->newClosure(nullptr, natMatchAllNext, 4);
  roots[4] = fromPtr(TAG_FUNC, nxt);
  const JSVal up[4] = {roots[2], roots[1], global ? JS_TRUE : JS_FALSE, uni ? JS_TRUE : JS_FALSE};
  for (u32 i = 0; i < 4; i++)
    nxt->upvals[i] = rt->newUpval(up[i]);
  attachNative<JSIterState, NK_ITER_STATE>(it, JSIterState{roots[4]});
  JSRuntime::wbObj(it);
  rt->gcTop = gf.prev;
  return roots[3];
}

JSVal natStrMatchAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("String.prototype.matchAll called on null or undefined");
  if (n > 0 && isRegExpArg(rt, a[0])) {
    JSVal flV = rt->getProp(a[0], rt->internProp("flags"));
    if (isNullish(flV))
      rt->throwTypeError("RegExp flags property is null or undefined");
    if (rt->toString(flV).find('g') == std::string::npos)
      rt->throwTypeError("String.prototype.matchAll called with a non-global RegExp argument");
  }
  if (JSVal fn = stringDelegate(rt, a, n, rt->propSymMatchAll); fn != JS_UNDEF)
    return rt->call(fn, a[0], &th, 1);
  JSVal roots[2] = {toStrVal(rt, th), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  roots[1] = stringToRe(rt, a, n, "g");
  JSVal fn = rt->getProp(roots[1], rt->propSymMatchAll);
  checkReMethod(rt, fn);
  JSVal res = rt->call(fn, roots[1], &roots[0], 1);
  rt->gcTop = gf.prev;
  return res;
}

JSVal natReSymSearch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.@@search called on non-object");
  JSVal roots[4] = {th, n > 0 ? a[0] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  JSVal res = fromNum(-1.0);
  if (isPlainRe(rt, roots[0])) {
    JSRegExp* re = asNativeVal<JSRegExp, NK_REGEXP>(roots[0]);
    ReRun run(rt, *re, roots[1]);
    if (run.find(0, re->sticky)) {
      recordLegacyReMatch(run, run.start(), run.end());
      res = fromNum((double)run.unitOf(run.start()));
    }
  } else {
    auto setIfOther = [&](JSVal old, JSVal v) {
      if (!sameValEq(rt, old, v))
        rt->setProp(roots[0], rt->propLastIndex, v, nullptr, true);
    };
    roots[2] = rt->getProp(roots[0], rt->propLastIndex);
    setIfOther(roots[2], fromNum(0.0));
    roots[3] = reExec(rt, roots[0], roots[1]);
    setIfOther(rt->getProp(roots[0], rt->propLastIndex), roots[2]);
    if (roots[3] != JS_NULL)
      res = rt->getProp(roots[3], rt->propIndex);
  }
  rt->gcTop = gf.prev;
  return res;
}

JSVal natStrSearch(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("String.prototype.search called on null or undefined");
  if (JSVal fn = stringDelegate(rt, a, n, rt->propSymSearch); fn != JS_UNDEF)
    return rt->call(fn, a[0], &th, 1);
  JSVal roots[2] = {toStrVal(rt, th), JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  roots[1] = stringToRe(rt, a, n, "");
  JSVal res = rt->call(rt->getProp(roots[1], rt->propSymSearch), roots[1], &roots[0], 1);
  rt->gcTop = gf.prev;
  return res;
}

JSVal natReSymSplit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.@@split called on non-object");
  JSVal roots[6] = {th, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 6};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  roots[4] = speciesCtor(rt, roots[0], rt->reCtor);
  // A limit that is an object can change the expression or its methods
  const bool plain = roots[4] == JS_UNDEF && !isObjectLike(roots[2]) && isPlainRe(rt, roots[0]);
  bool uni = false;
  if (!plain) {
    roots[3] = toStrVal(rt, rt->getProp(roots[0], rt->internProp("flags")));
    const std::string_view fl = strView(asPtr<JSString>(roots[3]));
    uni = fl.find_first_of("uv") != fl.npos;
    if (fl.find('y') == fl.npos)
      roots[3] = fromPtr(TAG_STR, rt->newString(std::string(fl) + 'y'));
    roots[3] = reSpeciesNew(rt, roots[4], roots[0], roots[3]);
  }
  const u32 lim = roots[2] == JS_UNDEF ? UINT32_MAX : (u32)vmToInt32(rt->toNumberVal(roots[2]));
  JSArray* out = rt->newArray(0);
  roots[4] = fromPtr(TAG_ARR, out);
  auto push = [&](JSVal v) {
    rt->arrAppend(out, v);
    return out->len < lim;
  };
  if (lim == 0) {
  } else if (plain) {
    ReRun run(rt, *asNativeVal<JSRegExp, NK_REGEXP>(roots[0]), roots[1]);
    const size_t size = run.s.size();
    size_t p = 0;
    bool more = true;
    if (size == 0)
      more = !run.find(0, true);
    for (size_t q = 0; more && q < size && run.find(q, false) && run.start() < size;) {
      const size_t at = run.start(), e = run.end();
      if (e == p) {
        q = run.step(at);
        continue;
      }
      more = push(run.sub((int32_t)p, (int32_t)at));
      p = q = e;
      for (u32 i = 1; more && i < run.ngrps; i++)
        more = push(run.group(i));
    }
    if (more)
      push(run.sub((int32_t)p, (int32_t)size));
  } else {
    const size_t size = strUnits(rt, roots[1]);
    bool more = size > 0 || reExec(rt, roots[3], roots[1]) == JS_NULL;
    size_t p = 0;
    for (size_t q = 0; more && q < size;) {
      rt->setProp(roots[3], rt->propLastIndex, fromNum((double)q), nullptr, true);
      roots[5] = reExec(rt, roots[3], roots[1]);
      size_t e = p;
      if (roots[5] != JS_NULL)
        e = (size_t)std::min(toLengthNum(rt, rt->getProp(roots[3], rt->propLastIndex)), (double)size);
      if (e == p) {
        q++;
        if (uni && !(asPtr<JSString>(roots[1])->flags & STR_ASCII))
          q += rt->matchText(asPtr<JSString>(roots[1]), false).byteOf(q).low;
        continue;
      }
      more = push(fromPtr(TAG_STR, rt->newString(strPart(rt, roots[1], p, q))));
      p = e;
      const double caps = toLengthNum(rt, rt->getProp(roots[5], rt->propLength));
      for (double i = 1; more && i < caps; i++)
        more = push(rt->getElem(roots[5], fromNum(i)));
      q = p;
    }
    if (more)
      push(fromPtr(TAG_STR, rt->newString(strPart(rt, roots[1], p, size))));
  }
  rt->gcTop = gf.prev;
  return roots[4];
}

JSVal natStrSplit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (isNullish(th))
    rt->throwTypeError("String.prototype.split called on null or undefined");
  if (n > 0 && isPlainRe(rt, a[0]) && isDefaultReProtoFn(rt, rt->propSymSplit, natReSymSplit, rt->reSplitFn)) {
    JSVal ca[2] = {th, n > 1 ? a[1] : JS_UNDEF};
    return natReSymSplit(rt, a[0], ca, 2);
  }
  if (JSVal fn = stringDelegate(rt, a, n, rt->propSymSplit); fn != JS_UNDEF) {
    JSVal ca[2] = {th, n > 1 ? a[1] : JS_UNDEF};
    return rt->call(fn, a[0], ca, 2);
  }
  JSVal roots[4] = {th, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  roots[0] = toStrVal(rt, roots[0]);
  const u32 lim = roots[2] == JS_UNDEF ? UINT32_MAX : (u32)vmToInt32(rt->toNumberVal(roots[2]));
  const bool noSep = roots[1] == JS_UNDEF;
  roots[1] = toStrVal(rt, roots[1]);
  JSArray* out = rt->newArray(0);
  roots[3] = fromPtr(TAG_ARR, out);
  std::string_view sep = strView(asPtr<JSString>(roots[1]));
  JSString* str = asPtr<JSString>(roots[0]);
  std::string_view s = strView(str);
  const bool ascii = (str->flags & STR_ASCII) != 0;
  // Half a character is found in the middle of a whole one, too
  const bool units = !ascii && (sep.empty() || vmStartsWithLow(sep) || vmEndsWithHigh(sep));
  auto push = [&](size_t from, size_t to) {
    if (units)
      s = rt->matchText(str, true).text;
    std::string part;
    if (units)
      part = s.substr(from, to - from);
    rt->arrAppend(out, from == 0 && to == s.size() ? roots[0]
                       : units                     ? fromPtr(TAG_STR, rt->newString(part))
                       : ascii                     ? fromPtr(TAG_STR, rt->partOf(str, (u32)from, (u32)(to - from)))
                                                   : fromPtr(TAG_STR, rt->newStringRaw(s.data() + from, (u32)(to - from))));
    return out->len < lim;
  };
  std::string halves;
  if (units) {
    s = rt->matchText(str, true).text;
    sep = halves = vmSplitSurrogates(sep);
  }
  if (lim == 0) {
  } else if (noSep) {
    rt->arrAppend(out, roots[0]);
  } else if (sep.empty() && ascii) {
    const u32 count = std::min((u32)s.size(), lim);
    rt->arrEnsure(out, count);
    for (u32 i = 0; i < count; i++)
      out->data[i] = fromPtr(TAG_STR, rt->asciiStrs[(u8)s[i]]);
    out->len = count;
    if (count)
      out->flags |= arrValFlags(out->data[0]);
  } else if (sep.empty()) {
    for (size_t i = 0, e; i < s.size(); i = e) {
      e = i + reCharLen((const u8*)s.data() + i, (const u8*)s.data() + s.size());
      if (!push(i, e))
        break;
    }
  } else {
    for (size_t pos = 0;;) {
      const size_t at = vmFind(s, sep, pos);
      if (!push(pos, std::min(at, s.size())) || at == s.npos)
        break;
      pos = at + sep.size();
    }
  }
  rt->gcTop = gf.prev;
  return roots[3];
}

// Replaces with an expression whose methods nobody has changed; roots: expression, string, string or function
JSVal rePlainReplace(JSRuntime* rt, JSVal* roots) {
  JSRegExp* re = asNativeVal<JSRegExp, NK_REGEXP>(roots[0]);
  const bool isFn = !isTag(roots[2], TAG_STR), global = re->global, sticky = re->sticky;
  ReRun run(rt, *re, roots[1]);
  size_t pos = 0;
  if (global) {
    re->lastIndex = 0;
  } else if (sticky && re->lastIndex) {
    if (re->lastIndex > run.units()) {
      re->lastIndex = 0;
      return roots[1];
    }
    pos = run.byteOf(re->lastIndex);
  }
  std::string_view repl = isFn ? std::string_view() : strView(asPtr<JSString>(roots[2]));
  const bool outAscii = !isFn && run.ascii && (asPtr<JSString>(roots[2])->flags & STR_ASCII);
  const bool dollar = !repl.empty() && std::memchr(repl.data(), '$', repl.size());
  static thread_local std::string out;
  out.clear();
  if (out.capacity() > (1u << 20))
    out.shrink_to_fit();

  // The one match and a short result, as most calls have it. roots[1] and roots[2] keep the parts
  auto isShort = [&](size_t cut) { return outAscii && !global && !dollar && run.s.size() - cut + repl.size() - 2 <= STR_INLINE_MAX - 2; };
  auto finishShort = [&](size_t b, size_t e) { return fromPtr(TAG_STR, rt->newShortAscii(run.s.substr(0, b), repl, run.s.substr(e))); };
  if (!isFn && !dollar && !sticky && run.eng.isPureLit && !run.eng.prefix.empty()) {
    const std::string& lit = run.eng.prefix;
    size_t from = 0;
    for (size_t at; (at = vmFind(run.s, lit, from)) != run.s.npos;) {
      if (isShort(lit.size())) {
        recordLegacyReMatch(run, at, at + lit.size());
        return finishShort(at, at + lit.size());
      }
      if (out.capacity() < run.s.size())
        out.reserve(run.s.size());
      out.append(run.s.data() + from, at - from).append(repl.data(), repl.size());
      from = at + lit.size();
      if (!global)
        break;
    }
    if (!from)
      return roots[1];
    recordLegacyReMatch(run, from - lit.size(), from);
    out.append(run.s.data() + from, run.s.size() - from);
    return run.finish(out, outAscii);
  }

  if (!run.find(pos, sticky)) {
    if (sticky)
      re->lastIndex = 0;
    return roots[1];
  }
  const bool hasNames = !run.eng.uniqueGroupNames.empty();
  size_t copied = 0;
  if (!isFn) {
    for (;;) {
      const size_t b = run.start(), e = run.end();
      if (isShort(e - b)) {
        recordLegacyReMatch(run, b, e);
        if (sticky)
          re->lastIndex = (u32)e;
        return finishShort(b, e);
      }
      if (out.capacity() < run.s.size())
        out.reserve(run.s.size());
      out.append(run.s.data() + copied, b - copied);
      auto put = [&](u32 g) {
        if (run.grps[g * 2] >= 0)
          out.append(run.s.data() + (size_t)run.grps[g * 2], (size_t)(run.grps[g * 2 + 1] - run.grps[g * 2]));
      };
      if (!dollar)
        out.append(repl.data(), repl.size());
      else
        expandReplacement(
            out, repl, run.ngrps - 1, hasNames, [&] { put(0); }, [&] { out.append(run.s.data(), b); },
            [&] { out.append(run.s.data() + e, run.s.size() - e); }, put,
            [&](const std::string& name) {
              if (const int g = findMatchedGroupIdx(run.eng, name, [&](u32 i) { return run.grps[i * 2]; }); g >= 0)
                put((u32)g);
            });
      checkTextSize(rt, out);
      copied = e;
      if (run.ngrps > 1)
        recordLegacyReMatch(run, b, e);
      if (!global || !run.find(e > b ? e : run.step(e), sticky)) {
        if (run.ngrps == 1)
          recordLegacyReMatch(run, b, e);
        break;
      }
    }
    if (!global && sticky)
      re->lastIndex = (u32)run.unitOf(copied);
    out.append(run.s.data() + copied, run.s.size() - copied);
    return run.finish(out, outAscii);
  }

  // All matches are found before the first call. What outlives a call is an array, as a call may leave by an exception
  JSVal keep[4] = {holdEngine(rt, roots[0]), JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, keep, 4};
  rt->gcTop = &gf;
  const u32 ngrps = run.ngrps;
  JSArray* found = rt->newArray(0);
  keep[1] = fromPtr(TAG_ARR, found);
  do {
    for (u32 i = 0; i < ngrps * 2; i++)
      rt->arrAppend(found, fromNum((double)run.grps[i]));
    recordLegacyReMatch(run, run.start(), run.end());
  } while (global && run.find(run.grps[1] > run.grps[0] ? run.end() : run.step(run.end()), sticky));
  if (!global && sticky)
    re->lastIndex = (u32)run.unitOf(run.end());
  std::vector<int32_t>().swap(run.more);
  JSArray* args = rt->newArray(ngrps + 3);
  keep[2] = fromPtr(TAG_ARR, args);
  JSArray* results = rt->newArray(0);
  keep[3] = fromPtr(TAG_ARR, results);
  auto off = [&](size_t at) { return (int32_t)asNum(found->data[at]); };
  for (size_t at = 0; at < found->len; at += ngrps * 2) {
    auto set = [&](u32 i, JSVal v) {
      args->data[i] = v;
      JSRuntime::wbArr(args);
    };
    u32 k = 0;
    for (; k < ngrps; k++)
      set(k, run.sub(off(at + k * 2), off(at + k * 2 + 1)));
    set(k++, fromNum((double)run.unitOf((size_t)off(at))));
    set(k++, roots[1]);
    if (hasNames) {
      set(k, makeGroupsObj(rt, run.eng, [&](u32 i) { return off(at + i * 2); }, [&](u32 i) { return args->data[i]; }));
      k++;
    }
    rt->arrAppend(results, toStrVal(rt, rt->call(roots[2], JS_UNDEF, args->data, k)));
  }
  if (!run.ascii)
    run.s = run.text().text;
  out.clear();
  bool allAscii = run.ascii;
  for (u32 i = 0; i < results->len; i++) {
    const JSString* r = asPtr<JSString>(results->data[i]);
    out.append(run.s, copied, (size_t)off((size_t)i * ngrps * 2) - copied).append(strView(r));
    allAscii &= (r->flags & STR_ASCII) != 0;
    copied = (size_t)off((size_t)i * ngrps * 2 + 1);
    checkTextSize(rt, out);
  }
  out.append(run.s, copied);
  rt->gcTop = gf.prev;
  return run.finish(out, allAscii);
}

JSVal natReSymReplace(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (!isObjectLike(th))
    rt->throwTypeError("RegExp.prototype.@@replace called on non-object");
  JSVal roots[5] = {th, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  roots[1] = toStrVal(rt, roots[1]);
  const bool isFn = JSRuntime::isCallableTarget(roots[2]);
  if (!isFn)
    roots[2] = toStrVal(rt, roots[2]);
  JSVal res;
  if (isPlainRe(rt, roots[0])) {
    res = rePlainReplace(rt, roots);
    rt->gcTop = gf.prev;
    return res;
  }
  const ReFlagBits fl = reFlagBits(rt, roots[0]);
  if (fl.global)
    rt->setProp(roots[0], rt->propLastIndex, fromNum(0.0), nullptr, true);
  JSArray* results = rt->newArray(0);
  roots[3] = fromPtr(TAG_ARR, results);
  while ((roots[4] = reExec(rt, roots[0], roots[1])) != JS_NULL) {
    rt->arrAppend(results, roots[4]);
    if (!fl.global)
      break;
    if (rt->toString(rt->getElem(roots[4], fromNum(0.0))).empty())
      stepReLastIndex(rt, roots[0], roots[1], fl.uni);
  }
  const size_t size = strUnits(rt, roots[1]);
  JSArray* pieces = rt->newArray(0);
  JSVal keep[3] = {fromPtr(TAG_ARR, pieces), JS_UNDEF, JS_UNDEF};  // parts of the result, arguments, named groups
  GcFrame gf2{rt->gcTop, keep, 3};
  rt->gcTop = &gf2;
  size_t next = 0;
  for (u32 i = 0; i < results->len; i++) {
    roots[4] = results->data[i];
    const double caps = std::max(toLengthNum(rt, rt->getProp(roots[4], rt->propLength)) - 1, 0.0);
    JSArray* args = rt->newArray(0);
    keep[1] = fromPtr(TAG_ARR, args);
    rt->arrAppend(args, toStrVal(rt, rt->getElem(roots[4], fromNum(0.0))));
    const size_t len = strUnits(rt, args->data[0]);
    const size_t pos = (size_t)std::clamp(toIntegerNum(rt, rt->getProp(roots[4], rt->propIndex)), 0.0, (double)size);
    for (double k = 1; k <= caps; k++) {
      JSVal c = rt->getElem(roots[4], fromNum(k));
      rt->arrAppend(args, c == JS_UNDEF ? c : toStrVal(rt, c));
    }
    keep[2] = rt->getProp(roots[4], rt->propGroups);
    JSVal piece;
    if (isFn) {
      rt->arrAppend(args, fromNum((double)pos));
      rt->arrAppend(args, roots[1]);
      if (keep[2] != JS_UNDEF)
        rt->arrAppend(args, keep[2]);
      piece = toStrVal(rt, rt->call(roots[2], JS_UNDEF, args->data, args->len));
    } else {
      if (keep[2] == JS_NULL)
        rt->throwTypeError("Cannot convert undefined or null to object");
      std::string text;
      auto put = [&](JSVal v) {
        if (v != JS_UNDEF)
          text += strView(asPtr<JSString>(v));
      };
      expandReplacement(
          text, strView(asPtr<JSString>(roots[2])), (u32)std::min(caps, 99.0), keep[2] != JS_UNDEF, [&] { put(args->data[0]); },
          [&] { text += strPart(rt, roots[1], 0, pos); }, [&] { text += strPart(rt, roots[1], std::min(pos + len, size), size); },
          [&](u32 g) { put(args->data[g]); },
          [&](const std::string& name) {
            JSVal v = rt->getProp(keep[2], rt->internProp(name));
            if (v != JS_UNDEF)
              text += rt->toString(v);
          });
      checkTextSize(rt, text);
      piece = fromPtr(TAG_STR, rt->newString(text));
    }
    if (pos >= next) {
      keep[2] = piece;
      rt->arrAppend(pieces, fromPtr(TAG_STR, rt->newString(strPart(rt, roots[1], next, pos))));
      rt->arrAppend(pieces, keep[2]);
      next = pos + len;
    }
  }
  std::string out;
  for (u32 i = 0; i < pieces->len; i++)
    out += strView(asPtr<JSString>(pieces->data[i]));
  if (next < size)
    out += strPart(rt, roots[1], next, size);
  res = fromPtr(TAG_STR, rt->newString(out));
  rt->gcTop = gf.prev;
  return res;
}

// --- JSON.parse & JSON.stringify ---

bool JsonParser::tryParseSimpleStr(std::string_view& out) {
  const char* d = s.data();
  size_t n = s.size(), p = pos + 1;
  while (p + 8 <= n) {
    uint64_t w;
    std::memcpy(&w, d + p, 8);
    uint64_t q = w ^ 0x2222222222222222ULL;
    uint64_t bs = w ^ 0x5c5c5c5c5c5c5c5cULL;
#if defined(__BYTE_ORDER__) && __BYTE_ORDER__ == __ORDER_BIG_ENDIAN__
    // Carry-free SWAR byte tests so right-to-left borrows cannot trigger false hits before the first match.
    constexpr uint64_t k7F = 0x7f7f7f7f7f7f7f7fULL;
    uint64_t hit = (~(((q & k7F) + k7F) | q) | ~(((bs & k7F) + k7F) | bs) |
                    ~(((w & k7F) + 0x6060606060606060ULL) | w)) &
                   0x8080808080808080ULL;
    if (hit) {
      p += (size_t)(__builtin_clzll(hit) >> 3);
#else
    uint64_t hit = (((q - 0x0101010101010101ULL) & ~q) | ((bs - 0x0101010101010101ULL) & ~bs) |
                    ((w - 0x2020202020202020ULL) & ~w)) &
                   0x8080808080808080ULL;
    if (hit) {
      p += (size_t)(__builtin_ctzll(hit) >> 3);
#endif
      if (d[p] == '"') {
        out = std::string_view(d + pos + 1, p - pos - 1);
        pos = p + 1;
        return true;
      }
      return false;
    }
    p += 8;
  }
  while (p < n) {
    unsigned char c = (unsigned char)d[p];
    if (c == '"') {
      out = std::string_view(d + pos + 1, p - pos - 1);
      pos = p + 1;
      return true;
    }
    if (c == '\\' || c < 0x20)
      return false;
    p++;
  }
  return false;
}

// The messages are those of V8: pages show them, and some read the position out of them
[[noreturn, gnu::cold, gnu::noinline]] void JsonParser::fail(const char* what, size_t at, const char* in) {
  size_t line = 1, start = 0;
  for (size_t i = 0; i < at; i++)
    if (s[i] == '\n' || (s[i] == '\r' && (i + 1 == s.size() || s[i + 1] != '\n'))) {
      line++;
      start = i + 1;
    }
  rt.throwSyntaxError(what + std::string(in) + " at position " + std::to_string(vmUtf16Len(s.substr(0, at))) + " (line " +
                      std::to_string(line) + " column " + std::to_string(vmUtf16Len(s.substr(start, at - start)) + 1) + ")");
}

[[noreturn, gnu::cold, gnu::noinline]] void JsonParser::failEscape() {
  while (pos < s.size() && vmHexVal((uint8_t)s[pos]) >= 0)
    pos++;
  fail("Bad Unicode escape", pos);
}

[[noreturn, gnu::cold, gnu::noinline]] void JsonParser::failName() {
  size_t before = pos;
  while (s[before - 1] != '{' && s[before - 1] != ',')
    before--;
  fail(s[before - 1] == '{' ? "Expected property name or '}'" : "Expected double-quoted property name", pos);
}

// What does not begin or continue a value, with up to ten units of the text on both sides
[[noreturn, gnu::cold, gnu::noinline]] void JsonParser::unexpected(size_t at) {
  for (std::string_view word : {"true", "false", "null"})
    if (s[at] == word[0])
      for (size_t i = 0; i < word.size() && at < s.size() && s[at] == word[i]; i++)
        at++;
  if (at >= s.size())
    rt.throwSyntaxError("Unexpected end of JSON input");
  for (std::string_view text : {"NaN", "Infinity", "undefined", "[object Object]"})
    if (s == text)
      rt.throwSyntaxError("\"" + std::string(s) + "\" is not valid JSON");
  const auto inside = [&](size_t i) { return i < s.size() && ((unsigned char)s[i] & 0xC0) == 0x80; };
  const auto back = [&](size_t i) { do i--; while (i && inside(i)); return i; };
  const auto next = [&](size_t i) { do i++; while (inside(i)); return i; };
  size_t from = 0, to = s.size();
  if (vmUtf16Len(s) > 20) {
    for (from = at; from && vmUtf16Len(s.substr(from, at - from)) < 10;)
      from = back(from);
    for (to = at; to < s.size() && vmUtf16Len(s.substr(at, to - at)) < 10;)
      to = next(to);
  }
  rt.throwSyntaxError("Unexpected token '" + std::string(s.substr(at, next(at) - at)) + "', " + (from ? "...\"" : "\"") +
                      std::string(s.substr(from, to - from)) + (to < s.size() ? "\"..." : "\"") + " is not valid JSON");
}

std::string JsonParser::parseRawStr() {
  pos++;  // skip '"'
  std::string out;
  const char* d = s.data();
  size_t n = s.size();
  while (pos < n) {
    unsigned char c = (unsigned char)d[pos];
    if (c == '"') {
      pos++;
      return out;
    }
    if (c < 0x20)
      fail("Bad control character in string literal", pos);
    if (c == '\\') {
      pos++;
      if (pos >= n)
        rt.throwSyntaxError("Unexpected end of JSON input");
      char e = d[pos++];
      switch (e) {
      case '"': out.push_back('"'); break;
      case '\\': out.push_back('\\'); break;
      case '/': out.push_back('/'); break;
      case 'b': out.push_back('\b'); break;
      case 'f': out.push_back('\f'); break;
      case 'n': out.push_back('\n'); break;
      case 'r': out.push_back('\r'); break;
      case 't': out.push_back('\t'); break;
      case 'u': {
        if (pos + 4 > n)
          failEscape();
        int h0 = vmHexVal((uint8_t)d[pos]);
        int h1 = vmHexVal((uint8_t)d[pos + 1]);
        int h2 = vmHexVal((uint8_t)d[pos + 2]);
        int h3 = vmHexVal((uint8_t)d[pos + 3]);
        if ((h0 | h1 | h2 | h3) < 0)
          failEscape();
        uint32_t cp = ((uint32_t)h0 << 12) | ((uint32_t)h1 << 8) | ((uint32_t)h2 << 4) | (uint32_t)h3;
        pos += 4;
        if (cp >= 0xD800 && cp <= 0xDBFF && pos + 6 <= n && d[pos] == '\\' && d[pos + 1] == 'u') {
          int l0 = vmHexVal((uint8_t)d[pos + 2]);
          int l1 = vmHexVal((uint8_t)d[pos + 3]);
          int l2 = vmHexVal((uint8_t)d[pos + 4]);
          int l3 = vmHexVal((uint8_t)d[pos + 5]);
          if ((l0 | l1 | l2 | l3) >= 0) {
            uint32_t lo = ((uint32_t)l0 << 12) | ((uint32_t)l1 << 8) | ((uint32_t)l2 << 4) | (uint32_t)l3;
            if (lo >= 0xDC00 && lo <= 0xDFFF) {
              cp = 0x10000u + (((cp - 0xD800u) << 10) | (lo - 0xDC00u));
              pos += 6;
            }
          }
        }
        utf8::append(out, cp);
        break;
      }
      default:
        fail("Bad escaped character", pos - 1);
      }
    } else {
      out.push_back((char)c);
      pos++;
    }
  }
  fail("Unterminated string", n);
}

// Of several members with the same key only the last one counts
void JsonParser::dropRepeated(size_t first) {
  auto& recs = src->recs;
  std::unordered_map<u32, u32> last;
  for (u32 c = (u32)first; c < recs.size(); c = recs[c].next) {
    auto [it, isNew] = last.emplace(recs[c].pid, c);
    if (isNew)
      continue;
    for (u32 i = it->second, end = recs[i].next; i < end; i++) {
      recs[i].val = JS_UNDEF;
      recs[i].pid = JSJsonSource::kNone;
    }
    it->second = c;
  }
}

// What JSON.stringify() sees of a list of the host: its enumerable own properties, without a prototype
[[gnu::noinline, gnu::cold]] JSVal hostListToObject(JSRuntime* rt, JSVal list) {
  JSVal roots[4] = {list, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  JSObject* o = rt->newObject(0, nullptr);
  o->proto = nullptr;
  roots[1] = fromPtr(TAG_OBJ, o);
  roots[2] = natObjectKeys(rt, JS_UNDEF, roots, 1);
  for (u32 i = 0; i < asPtr<JSArray>(roots[2])->len; i++) {
    JSVal k = rt->arrGetAt(asPtr<JSArray>(roots[2]), i);
    roots[3] = rt->getElem(roots[0], k);
    if (!isTag(roots[3], TAG_FUNC))
      createDataProp(*rt, asPtr<JSObject>(roots[1]), rt->propKeyId(k), roots[3]);
  }
  rt->gcTop = gf.prev;
  return roots[1];
}

bool jsonStringifyVal(JSRuntime* rt, JSVal v, std::string& out, size_t baseDepth, JSVal keyVal, int64_t keyIdx) {
  rt->checkStack();
  if (out.size() > kMaxStrLen)
    rt->throwRangeError("Invalid string length");
  bool fastBufJson = false;
  // Step 2: check & invoke .toJSON(key) on ALL Objects (OBJ/ARR/FUNC/TYPED) and BigInt.
  if (isTag(v, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(v);
    JSObject* op = rt->objProto;
    bool objProtoMaybe = (op->flags & (OBJ_HAS_ACC | OBJ_PROXY | OBJ_DICT | OBJ_EXOTIC_PROTO)) || rt->shapes[op->shapeId].hasToJSON;
    bool maybeToJson = objProtoMaybe ||
                       ((o->proto != op || (o->flags & (OBJ_HAS_ACC | OBJ_PROXY | OBJ_DICT | OBJ_EXOTIC_PROTO)))
                            ? (o->proto != op || (o->flags & (OBJ_HAS_ACC | OBJ_PROXY | OBJ_EXOTIC_PROTO)) || rt->objHasOwn(o, rt->propToJSON))
                            : rt->shapes[o->shapeId].hasToJSON);
    if (__builtin_expect(maybeToJson, 0)) {
      JSVal roots[4] = {v, keyVal, JS_UNDEF, JS_UNDEF};
      GcFrame gf{rt->gcTop, roots, 4};
      rt->gcTop = &gf;
      roots[2] = rt->getObjProp(asPtr<JSObject>(roots[0]), rt->propToJSON);
      if (JSRuntime::isCallableTarget(roots[2])) {
        roots[3] = roots[1] != JS_UNDEF
                       ? roots[1]
                       : (keyIdx >= 0 ? fromPtr(TAG_STR, rt->newString(std::to_string(keyIdx)))
                                      : fromPtr(TAG_STR, rt->emptyStr));
        v = rt->call(roots[2], roots[0], &roots[3], 1);
      }
      rt->gcTop = gf.prev;
    }
  } else if (isTag(v, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(v);
    JSObject* ap = rt->arrProto;
    JSObject* op = rt->objProto;
    bool arrMaybeToJson = (a->flags & (ARR_HAS_PROPS | ARR_CUSTOM_PROTO)) != 0 || a->flags >> ARR_REALM_SHIFT != rt->curRealm ||
                          (ap->flags & (OBJ_HAS_ACC | OBJ_PROXY | OBJ_DICT | OBJ_EXOTIC_PROTO)) || rt->shapes[ap->shapeId].hasToJSON ||
                          (op->flags & (OBJ_HAS_ACC | OBJ_PROXY | OBJ_DICT | OBJ_EXOTIC_PROTO)) || rt->shapes[op->shapeId].hasToJSON;
    if (__builtin_expect(arrMaybeToJson, 0)) {
      JSVal roots[4] = {v, keyVal, JS_UNDEF, JS_UNDEF};
      GcFrame gf{rt->gcTop, roots, 4};
      rt->gcTop = &gf;
      roots[2] = rt->getProp(roots[0], rt->propToJSON);
      if (JSRuntime::isCallableTarget(roots[2])) {
        roots[3] = roots[1] != JS_UNDEF
                       ? roots[1]
                       : (keyIdx >= 0 ? fromPtr(TAG_STR, rt->newString(std::to_string(keyIdx)))
                                      : fromPtr(TAG_STR, rt->emptyStr));
        v = rt->call(roots[2], roots[0], &roots[3], 1);
      }
      rt->gcTop = gf.prev;
    }
  } else if (isTag(v, TAG_FUNC) || isBigInt(v)) {
    JSVal roots[4] = {v, keyVal, JS_UNDEF, JS_UNDEF};
    GcFrame gf{rt->gcTop, roots, 4};
    rt->gcTop = &gf;
    roots[2] = rt->getProp(roots[0], rt->propToJSON);
    if (JSRuntime::isCallableTarget(roots[2])) {
      roots[3] = roots[1] != JS_UNDEF
                     ? roots[1]
                     : (keyIdx >= 0 ? fromPtr(TAG_STR, rt->newString(std::to_string(keyIdx)))
                                    : fromPtr(TAG_STR, rt->emptyStr));
      v = rt->call(roots[2], roots[0], &roots[3], 1);
    }
    rt->gcTop = gf.prev;
  } else if (isTag(v, TAG_TYPED)) {
    JSVal roots[4] = {v, keyVal, JS_UNDEF, JS_UNDEF};
    GcFrame gf{rt->gcTop, roots, 4};
    rt->gcTop = &gf;
    roots[2] = rt->getProp(roots[0], rt->propToJSON);
    if (JSRuntime::isCallableTarget(roots[2])) {
      if (isTag(roots[2], TAG_FUNC) && asPtr<JSClosure>(roots[2])->native == natBufToJSON &&
          (asPtr<JSTypedArray>(roots[0])->flags & TA_BUFFER)) {
        fastBufJson = true;
      } else {
        roots[3] = roots[1] != JS_UNDEF
                       ? roots[1]
                       : (keyIdx >= 0 ? fromPtr(TAG_STR, rt->newString(std::to_string(keyIdx)))
                                      : fromPtr(TAG_STR, rt->emptyStr));
        v = rt->call(roots[2], roots[0], &roots[3], 1);
      }
    }
    rt->gcTop = gf.prev;
  }
  // Step 4: unbox Number/String/Boolean/BigInt wrapper objects (after .toJSON).
  if (isTag(v, TAG_OBJ) && __builtin_expect(asPtr<JSObject>(v)->flags & OBJ_NATIVE, 0)) {
    if (isRawJson(v)) {
      appendRawJson(rt, v, out);
      return true;
    }
    JSVal root = v;
    GcFrame gf{rt->gcTop, &root, 1};
    rt->gcTop = &gf;
    v = jsonUnboxPrimitive(rt, root);
    rt->gcTop = gf.prev;
  }
  if (v == JS_UNDEF || isTag(v, TAG_FUNC) || isSym(v))
    return false;
  if (v == JS_NULL) {
    out.append("null", 4);
    return true;
  }
  if (v == JS_TRUE) {
    out.append("true", 4);
    return true;
  }
  if (v == JS_FALSE) {
    out.append("false", 5);
    return true;
  }
  if (isNum(v)) {
    double d = asNum(v);
    if (!std::isfinite(d))
      out.append("null", 4);
    else if (d >= -9007199254740991.0 && d <= 9007199254740991.0 && d == (double)(int64_t)d)
      vmAppendInt64((int64_t)d, out);
    else
      out += rt->toString(v);
    return true;
  }
  if (isTag(v, TAG_STR)) {
    jsonEscapeStr(strView(asPtr<JSString>(v)), out);
    return true;
  }
  if (isBigInt(v)) {
    rt->jsonVisited.resize(baseDepth);
    if (baseDepth == 0) {
      out.clear();
      out.shrink_to_fit();
    }
    rt->throwTypeError("Do not know how to serialize a BigInt");
  }
  auto checkCircular = [&]() {
    for (size_t ci = baseDepth; ci < rt->jsonVisited.size(); ci++)
      if (rt->jsonVisited[ci] == v) {
        rt->jsonVisited.resize(baseDepth);
        if (baseDepth == 0) {
          out.clear();
          out.shrink_to_fit();
        }
        rt->throwTypeError("Converting circular structure to JSON");
      }
  };
  if (isTag(v, TAG_OBJ)) {
    JSObject* o0 = asPtr<JSObject>(v);
    if (__builtin_expect(((o0->flags & OBJ_PROXY) && JSRuntime::isCallableTarget(v)) || o0 == rt->fnProto, 0))
      return false;
  }
  if (isTag(v, TAG_ARR) && __builtin_expect(asPtr<JSArray>(v)->flags & ARR_HOST_LIST, 0)) {
    checkCircular();
    rt->jsonVisited.push_back(v);
    JSVal plain = hostListToObject(rt, v);
    GcFrame gf{rt->gcTop, &plain, 1};
    rt->gcTop = &gf;
    jsonStringifyVal(rt, plain, out, baseDepth);
    rt->gcTop = gf.prev;
    rt->jsonVisited.pop_back();
    return true;
  }
  bool isProxyArr = isTag(v, TAG_OBJ) && __builtin_expect((asPtr<JSObject>(v)->flags & OBJ_PROXY) != 0 || rt->isArrayProto(v), 0) && rt->isArrayVal(v);
  if (isTag(v, TAG_ARR) || isProxyArr) {
    checkCircular();
    rt->jsonVisited.push_back(v);
    if (isTag(v, TAG_ARR)) {
      u32 alen = asPtr<JSArray>(v)->len;
      out.push_back('[');
      for (u32 i = 0; i < alen; i++) {
        if (i)
          out.push_back(',');
        JSArray* curA = asPtr<JSArray>(v);
        JSVal elem;
        if (__builtin_expect(!(curA->flags & (ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32 | ARR_HAS_PROPS | ARR_CUSTOM_PROTO)), 1)) {
          elem = (i < curA->len && i < curA->cap) ? curA->data[i] : JS_UNDEF;
          if (__builtin_expect(elem == JS_HOLE, 0))
            elem = rt->arrProtoHasElem ? rt->getElem(v, fromNum((double)i)) : JS_UNDEF;
        } else if (curA->flags & (ARR_HAS_PROPS | ARR_CUSTOM_PROTO)) {
          elem = rt->getElem(v, fromNum((double)i));
        } else if (rt->arrProtoHasElem && rt->isArrHole(curA, i)) {
          elem = rt->getElem(v, fromNum((double)i));
        } else {
          elem = (i < curA->len) ? rt->arrGetAt(curA, i) : JS_UNDEF;
        }
        if (!jsonStringifyVal(rt, elem, out, baseDepth, JS_UNDEF, (int64_t)i))
          out.append("null", 4);
      }
      out.push_back(']');
    } else {
      JSVal aRoots[2] = {v, JS_UNDEF};
      GcFrame agf{rt->gcTop, aRoots, 2};
      rt->gcTop = &agf;
      double ld = rt->toNumberVal(rt->getProp(aRoots[0], rt->propLength));
      u32 alen = (ld > 0.0 && std::isfinite(ld)) ? (u32)std::min<double>(ld, 1e7) : 0u;
      out.push_back('[');
      for (u32 i = 0; i < alen; i++) {
        if (i)
          out.push_back(',');
        aRoots[1] = rt->getElem(aRoots[0], fromNum((double)i));
        if (!jsonStringifyVal(rt, aRoots[1], out, baseDepth, JS_UNDEF, (int64_t)i))
          out.append("null", 4);
      }
      out.push_back(']');
      rt->gcTop = agf.prev;
    }
    rt->jsonVisited.pop_back();
    return true;
  }
  if (isTag(v, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(v);
    checkCircular();
    rt->jsonVisited.push_back(v);
    out.push_back('{');
    bool first = true;
    if (o->flags & OBJ_PROXY) {
      JSVal pRoots[4] = {v, JS_UNDEF, JS_UNDEF, JS_UNDEF};
      GcFrame pgf{rt->gcTop, pRoots, 4};
      rt->gcTop = &pgf;
      pRoots[1] = rt->proxyOwnKeys(o);
      if (isTag(pRoots[1], TAG_ARR)) {
        u32 klen = asPtr<JSArray>(pRoots[1])->len;
        for (u32 i = 0; i < klen; i++) {
          JSVal kv = rt->arrGetAt(asPtr<JSArray>(pRoots[1]), i);
          if (!isTag(kv, TAG_STR))
            continue;
          pRoots[2] = kv;
          pRoots[3] = rt->proxyGetOwnPropDesc(asPtr<JSObject>(pRoots[0]), pRoots[2]);
          if (!isTag(pRoots[3], TAG_OBJ) ||
              !isTruthy(rt->getObjProp(asPtr<JSObject>(pRoots[3]), rt->propEnumerable)))
            continue;
          pRoots[3] = rt->proxyGet(asPtr<JSObject>(pRoots[0]), pRoots[2], pRoots[0]);
          if (pRoots[3] == JS_UNDEF || isSym(pRoots[3]))
            continue;
          size_t mark = out.size();
          if (!first)
            out.push_back(',');
          jsonEscapeStr(strView(asPtr<JSString>(pRoots[2])), out);
          out.push_back(':');
          if (!jsonStringifyVal(rt, pRoots[3], out, baseDepth, pRoots[2])) {
            out.resize(mark);
            continue;
          }
          first = false;
        }
      }
      rt->gcTop = pgf.prev;
    } else if ((o->flags & (OBJ_DICT | OBJ_HAS_ACC)) || rt->shapes[o->shapeId].hasIdxKey) {
      JSVal aRoots[2] = {v, JS_UNDEF};
      GcFrame agf{rt->gcTop, aRoots, 2};
      rt->gcTop = &agf;
      const OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(o, true, false));
      for (u32 pid : ord) {
        JSObject* curO = asPtr<JSObject>(aRoots[0]);
        if (!rt->objHasOwnAny(curO, pid) || !rt->isPropEnumerable(curO, pid))
          continue;
        aRoots[1] = rt->getObjProp(curO, pid);
        if (aRoots[1] == JS_UNDEF || isSym(aRoots[1]))
          continue;
        size_t mark = out.size();
        if (!first)
          out.push_back(',');
        const std::string& jk = jsonPropKey(rt, pid);
        out.append(jk.data(), jk.size());
        if (!jsonStringifyVal(rt, aRoots[1], out, baseDepth, fromPtr(TAG_STR, rt->propStrs[pid]))) {
          out.resize(mark);
          continue;
        }
        first = false;
      }
      rt->gcTop = agf.prev;
    } else {
      u32 sid = o->shapeId;
      size_t nProps = rt->shapes[sid].propOrder.size();
      for (size_t idx = 0; idx < nProps; idx++) {
        u32 pid = rt->shapes[sid].propOrder[idx];
        if (rt->propIsSym[pid] || rt->isSlotHidden(o, pid))
          continue;
        JSVal pv = JS_UNDEF;
        if (__builtin_expect(o->shapeId == sid && !(o->flags & (OBJ_DICT | OBJ_HAS_ACC)), 1)) {
          pv = o->slots[idx];
        } else {
          if (!rt->objHasOwnAny(o, pid) || !rt->isPropEnumerable(o, pid))
            continue;
          pv = rt->getObjProp(o, pid);
        }
        if (pv == JS_UNDEF || isSym(pv))
          continue;
        size_t mark = out.size();
        if (!first)
          out.push_back(',');
        const std::string& jk = jsonPropKey(rt, pid);
        out.append(jk.data(), jk.size());
        if (isNum(pv)) {
          double d = asNum(pv);
          if (!std::isfinite(d))
            out.append("null", 4);
          else if (d >= -9007199254740991.0 && d <= 9007199254740991.0 && d == (double)(int64_t)d)
            vmAppendInt64((int64_t)d, out);
          else
            out += rt->toString(pv);
        } else if (isTag(pv, TAG_STR)) {
          jsonEscapeStr(strView(asPtr<JSString>(pv)), out);
        } else if (pv == JS_TRUE) {
          out.append("true", 4);
        } else if (pv == JS_FALSE) {
          out.append("false", 5);
        } else if (pv == JS_NULL) {
          out.append("null", 4);
        } else if (!jsonStringifyVal(rt, pv, out, baseDepth, fromPtr(TAG_STR, rt->propStrs[pid]))) {
          out.resize(mark);
          continue;
        }
        first = false;
      }
    }
    out.push_back('}');
    rt->jsonVisited.pop_back();
    return true;
  }
  if (isTag(v, TAG_TYPED)) {
    checkCircular();
    rt->jsonVisited.push_back(v);
    JSTypedArray* t = asPtr<JSTypedArray>(v);
    u32 tlen = t->len;
    if (fastBufJson) {
      out += "{\"type\":\"Buffer\",\"data\":[";
      const uint8_t* p = (const uint8_t*)t->data;
      for (u32 i = 0; i < tlen; i++) {
        if (i)
          out.push_back(',');
        vmAppendInt64(p[i], out);
      }
      out += "]}";
      rt->jsonVisited.pop_back();
      return true;
    }
    out.push_back('{');
    for (u32 i = 0; i < tlen; i++) {
      if (i)
        out.push_back(',');
      out.push_back('"');
      vmAppendInt64(i, out);
      out += "\":";
      jsonStringifyVal(rt, rt->getElem(v, fromNum((double)i)), out, baseDepth, JS_UNDEF, (int64_t)i);
    }
    out.push_back('}');
    rt->jsonVisited.pop_back();
    return true;
  }
  out.append("null", 4);
  return true;
}

// Appends the keys of an object to `pids` if it has only plain members, and none whose place differs from the order of creation
bool JsonReviver::addKeys(const JSObject* o) {
  if (!isPlain(o))
    return false;
  const size_t from = pids.size();
  if (o->flags & OBJ_DICT) {
    const std::vector<u32> keys = rt->asDict(o)->orderedKeys();
    pids.insert(pids.end(), keys.begin(), keys.end());
  } else {
    const std::vector<u32>& keys = rt->shapes[o->shapeId].propOrder;
    pids.insert(pids.end(), keys.begin(), keys.end());
  }
  for (size_t i = from; i < pids.size(); i++)
    if (u32 idx; rt->propIsSym[pids[i]] || rt->isArrayIndexPid(pids[i], idx)) {
      pids.resize(from);
      return false;
    }
  return true;
}

// CreateDataProperty, or [[Delete]] for undefined; what an object refuses is no error. The caller holds all three
void JsonReviver::put(JSVal obj, JSVal key, u32 idx, JSVal v) {
  if (v == JS_UNDEF) {
    rt->delElem(obj, key);
    return;
  }
  if (isTag(obj, TAG_ARR)) {
    JSArray* a = asPtr<JSArray>(obj);
    if (idx < a->len && !(a->flags & (ARR_FROZEN | ARR_SPARSE | ARR_BIG_SPARSE | ARR_HAS_PROPS | ARR_RE_MATCH | ARR_HOST_LIST))) {
      rt->invalidateArrVal(a);
      rt->arrSetAt(a, idx, v);
      return;
    }
  } else if (isTag(obj, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(obj);
    const u32 pid = rt->propKeyId(key);
    if (isPlain(o) && rt->objHasOwn(o, pid)) {
      rt->setObjProp(o, pid, v);
      return;
    }
  }
  JSVal desc = makeDataDesc(rt, v, true, true, true);
  GcFrame gf{rt->gcTop, &desc, 1};
  rt->gcTop = &gf;
  definePropertyCore(rt, obj, key, desc, false);
  rt->gcTop = gf.prev;
}

// The member `pid` of the object `at`; `cur` is where it is if the keys are in the order of the text
u32 JsonReviver::member(u32 at, u32& cur, u32 pid, bool& indexed) {
  const auto& recs = src->recs;
  const u32 end = recs[at].next;
  if (cur < end && recs[cur].pid == pid) {
    const u32 c = cur;
    cur = recs[c].next;
    return c;
  }
  if (!indexed) {
    indexed = true;
    for (u32 c = at + 1; c < end; c = recs[c].next)
      if (recs[c].pid != kNone)
        src->byKey[(u64)at << 32 | recs[c].pid] = c;
  }
  const auto it = src->byKey.find((u64)at << 32 | pid);
  return it == src->byKey.end() ? kNone : it->second;
}

// `at`: what the text had here, if anything
JSVal JsonReviver::walk(JSVal holder, JSVal name, u32 at) {
  rt->checkStack();
  JSVal roots[7] = {holder, name, JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF};
  JSVal &val = roots[2], &ctx = roots[3], &keys = roots[4], &key = roots[5], &elem = roots[6];
  GcFrame gf{rt->gcTop, roots, 7};
  rt->gcTop = &gf;
  val = rt->getElem(holder, name);
  if (at != kNone && !jsSameValue(src->recs[at].val, val))
    at = kNone;  // the reviver replaced it
  const bool isObj = isObjectLike(val);
  if (isObj) {
    const u32 end = at != kNone ? src->recs[at].next : 0;
    u32 cur = at != kNone ? at + 1 : 0;
    if (rt->isArrayVal(val)) {
      const double n = isTag(val, TAG_ARR) ? asPtr<JSArray>(val)->len : rt->toNumberVal(rt->getProp(val, rt->propLength));
      for (double i = 0; i < n && i < 9007199254740991.0; i++) {
        u32 c = kNone;
        if (cur < end)
          cur = src->recs[c = cur].next;
        key = fromPtr(TAG_STR, rt->newString(std::to_string((u64)i)));
        elem = walk(val, key, c);
        put(val, key, i < kNone ? (u32)i : kNone, elem);
      }
    } else if (const size_t from = pids.size(); isTag(val, TAG_OBJ) && addKeys(asPtr<JSObject>(val))) {
      bool indexed = false;
      for (size_t i = from, to = pids.size(); i < to; i++) {
        const u32 pid = pids[i], c = at != kNone ? member(at, cur, pid, indexed) : kNone;
        key = fromPtr(TAG_STR, rt->propStrs[pid]);
        elem = walk(val, key, c);
        put(val, key, kNone, elem);
      }
      pids.resize(from);
    } else {
      keys = natObjectKeys(rt, JS_UNDEF, &val, 1);
      bool indexed = false;
      for (u32 i = 0; i < asPtr<JSArray>(keys)->len; i++) {
        key = rt->arrGetAt(asPtr<JSArray>(keys), i);
        const u32 c = at != kNone ? member(at, cur, rt->propKeyId(key), indexed) : kNone;
        elem = walk(val, key, c);
        put(val, key, kNone, elem);
      }
    }
  }
  if (src)
    ctx = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
  if (at != kNone && !isObj) {
    const JSJsonSource::Rec& r = src->recs[at];
    elem = fromPtr(TAG_STR, rt->newString(strView(asPtr<JSString>(text)).substr(r.start, r.len)));
    createDataProp(*rt, asPtr<JSObject>(ctx), pidSource, elem);
  }
  JSVal ca[3] = {name, val, ctx};
  const JSVal res = rt->call(reviver, holder, ca, src ? 3 : 2);
  rt->gcTop = gf.prev;
  return res;
}

[[gnu::noinline, gnu::cold]] bool jsonStringifyFull(JSRuntime* rt, const JsonStringifyOpts& opts, std::vector<JSVal>& stk,
                                                           size_t baseDepth, JSVal holder, JSVal key, JSVal v, const std::string& indent, std::string& out) {
  rt->checkStack();
  JSVal roots[4] = {holder, key, v, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 4};
  rt->gcTop = &gf;
  // Step 2: check & invoke .toJSON(key) on ALL Objects (OBJ/ARR/FUNC/TYPED) and BigInt.
  if (isObjectLike(roots[2]) || isBigInt(roots[2])) {
    roots[3] = rt->getProp(roots[2], rt->propToJSON);
    if (JSRuntime::isCallableTarget(roots[3])) {
      JSVal kArg = roots[1];
      roots[2] = rt->call(roots[3], roots[2], &kArg, 1);
      v = roots[2];
    }
    roots[3] = JS_UNDEF;
  }
  // Step 3: invoke replacer function.
  if (JSRuntime::isCallableTarget(opts.replacerFn)) {
    JSVal ca[2] = {roots[1], roots[2]};
    roots[2] = rt->call(opts.replacerFn, roots[0], ca, 2);
    v = roots[2];
  }
  // Step 4: unbox Number/String/Boolean/BigInt wrapper objects.
  if (isTag(roots[2], TAG_OBJ)) {
    if (isRawJson(roots[2])) {
      appendRawJson(rt, roots[2], out);
      rt->gcTop = gf.prev;
      return true;
    }
    roots[2] = jsonUnboxPrimitive(rt, roots[2]);
    v = roots[2];
  }
  if (v == JS_UNDEF || isTag(v, TAG_FUNC) || isSym(v) ||
      (isTag(v, TAG_OBJ) &&
       (((asPtr<JSObject>(v)->flags & OBJ_PROXY) && JSRuntime::isCallableTarget(v)) ||
        asPtr<JSObject>(v) == rt->fnProto))) {
    rt->gcTop = gf.prev;
    return false;
  }
  if (v == JS_NULL) {
    out.append("null", 4);
    rt->gcTop = gf.prev;
    return true;
  }
  if (v == JS_TRUE) {
    out.append("true", 4);
    rt->gcTop = gf.prev;
    return true;
  }
  if (v == JS_FALSE) {
    out.append("false", 5);
    rt->gcTop = gf.prev;
    return true;
  }
  if (isBigInt(v)) {
    stk.resize(baseDepth);
    if (baseDepth == 0)
      out.clear();
    rt->gcTop = gf.prev;
    rt->throwTypeError("Do not know how to serialize a BigInt");
  }
  if (isNum(v)) {
    double d = asNum(v);
    if (!std::isfinite(d))
      out.append("null", 4);
    else if (d >= -9007199254740991.0 && d <= 9007199254740991.0 && d == (double)(int64_t)d)
      vmAppendInt64((int64_t)d, out);
    else
      out += rt->toString(v);
    rt->gcTop = gf.prev;
    return true;
  }
  if (isTag(v, TAG_STR)) {
    jsonEscapeStr(strView(asPtr<JSString>(v)), out);
    rt->gcTop = gf.prev;
    return true;
  }
  for (size_t ci = baseDepth; ci < stk.size(); ci++)
    if (stk[ci] == v) {
      stk.resize(baseDepth);
      if (baseDepth == 0)
        out.clear();
      rt->gcTop = gf.prev;
      rt->throwTypeError("Converting circular structure to JSON");
    }
  bool isProxyArr = isTag(roots[2], TAG_OBJ) && rt->isArrayVal(roots[2]);
  stk.push_back(v);
  std::string stepBack = indent;
  std::string nextIndent = indent + opts.gap;
  if (isTag(v, TAG_ARR) && (asPtr<JSArray>(v)->flags & ARR_HOST_LIST))
    v = roots[2] = hostListToObject(rt, v);
  if (isTag(v, TAG_ARR) || isProxyArr) {
    u32 alen = 0;
    if (isTag(roots[2], TAG_ARR)) {
      alen = asPtr<JSArray>(roots[2])->len;
    } else {
      double ld = rt->toNumberVal(rt->getProp(roots[2], rt->propLength));
      alen = (ld > 0.0 && std::isfinite(ld)) ? (u32)std::min<double>(ld, 1e7) : 0u;
    }
    if (alen == 0) {
      out.append("[]", 2);
    } else {
      out.push_back('[');
      for (u32 i = 0; i < alen; i++) {
        if (i)
          out.push_back(',');
        if (!opts.gap.empty()) {
          out.push_back('\n');
          out += nextIndent;
        }
        JSVal kStr = fromPtr(TAG_STR, rt->newString(std::to_string(i)));
        JSVal elem;
        if (isTag(roots[2], TAG_ARR)) {
          JSArray* curA = asPtr<JSArray>(roots[2]);
          if (!(curA->flags & (ARR_SPARSE | ARR_BIG_SPARSE | ARR_I32 | ARR_HAS_PROPS | ARR_CUSTOM_PROTO))) {
            elem = (i < curA->len && i < curA->cap) ? curA->data[i] : JS_UNDEF;
            if (elem == JS_HOLE)
              elem = rt->arrProtoHasElem ? rt->getElem(roots[2], fromNum((double)i)) : JS_UNDEF;
          } else if (curA->flags & (ARR_HAS_PROPS | ARR_CUSTOM_PROTO)) {
            elem = rt->getElem(roots[2], fromNum((double)i));
          } else if (rt->arrProtoHasElem && rt->isArrHole(curA, i)) {
            elem = rt->getElem(roots[2], fromNum((double)i));
          } else {
            elem = (i < curA->len) ? rt->arrGetAt(curA, i) : JS_UNDEF;
          }
        } else {
          elem = rt->getElem(roots[2], fromNum((double)i));
        }
        if (!jsonStringifyFull(rt, opts, stk, baseDepth, roots[2], kStr, elem, nextIndent, out))
          out.append("null", 4);
      }
      if (!opts.gap.empty()) {
        out.push_back('\n');
        out += stepBack;
      }
      out.push_back(']');
    }
    stk.pop_back();
    rt->gcTop = gf.prev;
    return true;
  }
  if (isTag(v, TAG_OBJ) || isTag(v, TAG_TYPED)) {
    std::string inner;
    bool first = true;
    auto emitPair = [&](const std::string& kn, JSVal kStr, JSVal pv) {
      JSVal pairRoots[2] = {kStr, pv};
      GcFrame pgf{rt->gcTop, pairRoots, 2};
      rt->gcTop = &pgf;
      std::string piece;
      if (jsonStringifyFull(rt, opts, stk, baseDepth, roots[2], pairRoots[0], pairRoots[1], nextIndent, piece)) {
        if (!first)
          inner.push_back(',');
        first = false;
        if (!opts.gap.empty()) {
          inner.push_back('\n');
          inner += nextIndent;
        }
        jsonEscapeStr(kn, inner);
        inner.push_back(':');
        if (!opts.gap.empty())
          inner.push_back(' ');
        inner += piece;
      }
      rt->gcTop = pgf.prev;
    };
    if (isTag(v, TAG_OBJ)) {
      JSObject* o = asPtr<JSObject>(roots[2]);
      if (opts.hasPropList) {
        for (const std::string& kn : opts.propList) {
          u32 pid = rt->internProp(kn);
          roots[3] = fromPtr(TAG_STR, rt->newString(kn));
          JSVal pv = rt->getObjProp(asPtr<JSObject>(roots[2]), pid);
          emitPair(kn, roots[3], pv);
          roots[3] = JS_UNDEF;
        }
      } else if (o->flags & OBJ_PROXY) {
        JSVal prRoots[3] = {JS_UNDEF, JS_UNDEF, JS_UNDEF};
        GcFrame prgf{rt->gcTop, prRoots, 3};
        rt->gcTop = &prgf;
        prRoots[0] = rt->proxyOwnKeys(o);
        if (isTag(prRoots[0], TAG_ARR)) {
          u32 klen = asPtr<JSArray>(prRoots[0])->len;
          for (u32 i = 0; i < klen; i++) {
            JSVal kv = rt->arrGetAt(asPtr<JSArray>(prRoots[0]), i);
            if (!isTag(kv, TAG_STR))
              continue;
            prRoots[1] = kv;
            prRoots[2] = rt->proxyGetOwnPropDesc(asPtr<JSObject>(roots[2]), prRoots[1]);
            if (!isTag(prRoots[2], TAG_OBJ) ||
                !isTruthy(rt->getObjProp(asPtr<JSObject>(prRoots[2]), rt->propEnumerable)))
              continue;
            prRoots[2] = rt->proxyGet(asPtr<JSObject>(roots[2]), prRoots[1], roots[2]);
            std::string kn(strView(asPtr<JSString>(prRoots[1])));
            emitPair(kn, prRoots[1], prRoots[2]);
          }
        }
        rt->gcTop = prgf.prev;
      } else {
        OnFrame<std::vector<u32>> ord(rt, rt->objAllOwnKeys(o, true, false));
        ord.erase(std::remove_if(ord.begin(), ord.end(), [&](u32 pid) { return !rt->isPropEnumerable(o, pid); }), ord.end());
        for (u32 pid : ord) {
          JSVal pv = rt->getObjProp(asPtr<JSObject>(roots[2]), pid);
          emitPair(rt->propNames[pid], fromPtr(TAG_STR, rt->propStrs[pid]), pv);
        }
      }
    } else if (opts.hasPropList) {
      for (const std::string& kn : opts.propList) {
        roots[3] = fromPtr(TAG_STR, rt->newString(kn));
        JSVal pv = rt->getElem(roots[2], roots[3]);
        emitPair(kn, roots[3], pv);
        roots[3] = JS_UNDEF;
      }
    } else {
      u32 tlen = asPtr<JSTypedArray>(roots[2])->len;
      for (u32 i = 0; i < tlen; i++) {
        std::string kn = std::to_string(i);
        roots[3] = fromPtr(TAG_STR, rt->newString(kn));
        JSVal pv = rt->getElem(roots[2], fromNum((double)i));
        emitPair(kn, roots[3], pv);
        roots[3] = JS_UNDEF;
      }
    }
    if (first) {
      out.append("{}", 2);
    } else {
      out.push_back('{');
      out += inner;
      if (!opts.gap.empty()) {
        out.push_back('\n');
        out += stepBack;
      }
      out.push_back('}');
    }
    stk.pop_back();
    rt->gcTop = gf.prev;
    return true;
  }
  stk.pop_back();
  out.append("null", 4);
  rt->gcTop = gf.prev;
  return true;
}

JSVal natJsonParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwSyntaxError("Unexpected end of JSON input");
  rt->maybeGC();
  JSVal roots[6 + JsonParser::VCACHE];
  for (JSVal& r : roots)
    r = JS_UNDEF;
  JSVal &text = roots[0], &reviver = roots[1], &srcObj = roots[2], &holder = roots[3], &name = roots[4], &res = roots[5];
  text = a[0];
  reviver = n > 1 ? a[1] : JS_UNDEF;
  GcFrame gf{rt->gcTop, roots, countof(roots)};
  rt->gcTop = &gf;
  if (!isTag(text, TAG_STR))
    text = fromPtr(TAG_STR, rt->newString(rt->toText(text)));
  JsonParser jp{*rt, strView(asPtr<JSString>(text)), 0, {}, roots + 6, {}};
  if (!JSRuntime::isCallableTarget(reviver)) {
    res = jp.parseAll<false>();
  } else {
    if (JsonReviver::wantsContext(rt, reviver)) {
      srcObj = fromPtr(TAG_OBJ, rt->newObject(0, nullptr));
      jp.src = attachNative<JSJsonSource, NK_JSON_SOURCE>(asPtr<JSObject>(srcObj));
      res = jp.parseAll<true>();
      jp.src->complete = true;
      JSRuntime::wbObj(asPtr<JSObject>(srcObj));
    } else {
      res = jp.parseAll<false>();
    }
    holder = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
    name = fromPtr(TAG_STR, rt->newString(""));
    createDataProp(*rt, asPtr<JSObject>(holder), rt->internProp(""), res);
    bool ok = false;
    {
      JsonReviver walker{rt, reviver, text, jp.src, {}};
      ErrFrame ef;
      rt->pushErrFrame(ef);
      if (!setjmp(ef.env)) {
        res = walker.walk(holder, name, jp.src ? 0 : JsonReviver::kNone);
        ok = true;
      }
      rt->errTop = ef.prev;
    }
    if (!ok)
      rt->throwVal(rt->thrownVal);
  }
  rt->gcTop = gf.prev;
  return res;
}

// ECMA-262 25.5.3: an object that JSON.stringify() writes as the text that it was made from
JSVal natJsonRawJson(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  rt->maybeGC();
  JSVal roots[2] = {n ? a[0] : JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (!isTag(roots[0], TAG_STR))
    roots[0] = fromPtr(TAG_STR, rt->newString(rt->toText(roots[0])));
  const std::string_view sv = strView(asPtr<JSString>(roots[0]));
  const auto isWs = [](char c) { return c == '\t' || c == '\n' || c == '\r' || c == ' '; };
  if (sv.empty() || isWs(sv.front()) || isWs(sv.back()) || sv.front() == '{' || sv.front() == '[')
    rt->throwSyntaxError("Invalid value for JSON.rawJSON");
  JsonParser jp{*rt, sv, 0, {}, nullptr, {}};
  jp.parseAll<false>();
  JSObject* o = rt->newObject(0, nullptr);
  o->proto = nullptr;
  roots[1] = fromPtr(TAG_OBJ, o);
  rt->setObjProp(o, rt->internProp("rawJSON"), roots[0]);
  o->flags |= OBJ_NATIVE;
  ObjSlabPool::markSlow(o);
  o->nativeKind = NK_RAW_JSON;
  natObjectFreeze(rt, JS_UNDEF, &roots[1], 1);
  rt->gcTop = gf.prev;
  return roots[1];
}

JSVal natJsonStringify(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_UNDEF;
  rt->maybeGC();
  bool hasRep = (n > 1 && !isNullish(a[1]));
  bool hasSpace = (n > 2 && !isNullish(a[2]));
  if (!hasRep && !hasSpace) {
    size_t baseDepth = rt->jsonVisited.size();
    bool reentrant = rt->jsonStringifyDepth > 0;
    std::string localOut;
    std::string& out = reentrant ? localOut : rt->jsonScratch;
    out.clear();
    if (!reentrant && out.capacity() < 4096)
      out.reserve(4096);
    rt->jsonStringifyDepth++;
    bool ok = jsonStringifyVal(rt, a[0], out, baseDepth);
    rt->jsonStringifyDepth--;
    rt->jsonVisited.resize(baseDepth);
    JSVal res = ok ? fromPtr(TAG_STR, rt->newString(out)) : JS_UNDEF;
    if (!reentrant && rt->jsonScratch.capacity() > 262144)
      std::string().swap(rt->jsonScratch);
    return res;
  }
  JSVal roots[5] = {a[0], hasRep ? a[1] : JS_UNDEF, hasSpace ? a[2] : JS_UNDEF, JS_UNDEF, JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  JsonStringifyOpts opts;
  if (hasRep) {
    if (JSRuntime::isCallableTarget(roots[1])) {
      opts.replacerFn = roots[1];
    } else if (rt->isArrayVal(roots[1])) {
      opts.hasPropList = true;
      std::unordered_set<std::string> seen;
      u32 rlen = 0;
      if (isTag(roots[1], TAG_ARR)) {
        rlen = asPtr<JSArray>(roots[1])->len;
      } else {
        double ld = rt->toNumberVal(rt->getProp(roots[1], rt->propLength));
        rlen = (ld > 0 && std::isfinite(ld)) ? (u32)std::min<double>(ld, 1e7) : 0u;
      }
      for (u32 i = 0; i < rlen; i++) {
        JSVal it = isTag(roots[1], TAG_ARR) ? rt->arrRead(asPtr<JSArray>(roots[1]), i)
                                            : rt->getElem(roots[1], fromNum((double)i));
        bool include = isTag(it, TAG_STR) || isNum(it);
        if (!include) {
          if (auto* pb = asNativeVal<JSPrimBox, NK_PRIM_BOX>(it))
            include = isTag(pb->val, TAG_STR) || isNum(pb->val);
        }
        if (include) {
          roots[3] = it;
          std::string ks = rt->toString(roots[3]);
          roots[3] = JS_UNDEF;
          if (seen.insert(ks).second)
            opts.propList.push_back(std::move(ks));
        }
      }
    }
  }
  if (hasSpace) {
    JSVal spv = roots[2];
    if (auto* pb = asNativeVal<JSPrimBox, NK_PRIM_BOX>(spv)) {
      if (isNum(pb->val))
        spv = fromNum(rt->toNumberVal(roots[2]));
      else if (isTag(pb->val, TAG_STR)) {
        JSVal prim = rt->toPrimitive(roots[2], "string");
        if (isSym(prim))
          rt->throwTypeError("Cannot convert a Symbol value to a string");
        spv = isTag(prim, TAG_STR) ? prim : fromPtr(TAG_STR, rt->newString(rt->toString(prim)));
      }
    }
    if (isNum(spv)) {
      double d = asNum(spv);
      int sp = std::isnan(d) ? 0 : (d <= 0.0 ? 0 : (d >= 10.0 ? 10 : (int)std::trunc(d)));
      opts.gap.assign((size_t)sp, ' ');
    } else if (isTag(spv, TAG_STR)) {
      JSString* ss = asPtr<JSString>(spv);
      std::string_view sv = strView(ss);
      if (ss->flags & STR_ASCII)
        opts.gap.assign(sv.substr(0, std::min<size_t>(10, sv.size())));
      else
        opts.gap = rt->strU16Slice(ss, 0, 10);
    }
  }
  JSObject* wrapper = rt->newObject(0, rt->objProto);
  roots[3] = fromPtr(TAG_OBJ, wrapper);
  roots[4] = fromPtr(TAG_STR, rt->newString(""));
  createDataProp(*rt, asPtr<JSObject>(roots[3]), rt->internProp(""), roots[0]);
  size_t baseDepth = rt->jsonVisited.size();
  bool reentrant = rt->jsonStringifyDepth > 0;
  std::string localOut;
  std::string& out = reentrant ? localOut : rt->jsonScratch;
  out.clear();
  rt->jsonStringifyDepth++;
  bool ok = jsonStringifyFull(rt, opts, rt->jsonVisited, baseDepth, roots[3], roots[4], roots[0], "", out);
  rt->jsonStringifyDepth--;
  rt->jsonVisited.resize(baseDepth);
  JSVal res = ok ? fromPtr(TAG_STR, rt->newString(out)) : JS_UNDEF;
  if (!reentrant && rt->jsonScratch.capacity() > 262144)
    std::string().swap(rt->jsonScratch);
  rt->gcTop = gf.prev;
  return res;
}
