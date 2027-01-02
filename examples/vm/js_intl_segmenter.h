// rivr - Intl.Segmenter: characters, words and sentences of Unicode (UAX #29), over lib/unicode
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

#include "lib/unicode/graphemes.h"
#include "lib/unicode/segments.h"

inline constexpr const char* kIntlGranularities[] = {"grapheme", "word", "sentence"};

[[gnu::noinline, gnu::cold]] JSVal natIntlSegCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::cold]] inline JSVal natIntlSegResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const seg = intlThis<JSIntlSegmenter, NK_INTL_SEG>(rt, th, "Segmenter", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", seg->locale);
  intlSetText(rt, o, "granularity", kIntlGranularities[(size_t)seg->what]);
  return fromPtr(TAG_OBJ, o);
}

bool intlNextSegment(JSIntlSegments& s);
JSVal intlSegmentData(JSRuntime* rt, const JSIntlSegments& s);
// The segments of a text, and what goes over them: the same with another prototype
inline JSVal intlSegments(JSRuntime* rt, JSObject* proto, JSVal text, JSIntlSegmenter::What what) {
  GcFrame gf{rt->gcTop, &text, 1};
  rt->gcTop = &gf;
  JSObject* const o = rt->newObject(0, proto);
  JSIntlSegments s;
  s.text = text;
  s.what = what;
  s.iterator = proto == rt->intlSegIterProto;
  attachNative<JSIntlSegments, NK_INTL_SEGMENTS>(o, std::move(s));
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, o);
}
inline JSIntlSegments& intlThisSegments(JSRuntime* rt, JSVal th, bool iterator, const char* name) {
  auto* const s = asNativeVal<JSIntlSegments, NK_INTL_SEGMENTS>(th);
  if (!s || s->iterator != iterator)
    rt->throwTypeError("Method " + std::string(name) + " called on incompatible receiver");
  return *s;
}
inline JSVal natIntlSegSegment(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* const seg = intlThis<JSIntlSegmenter, NK_INTL_SEG>(rt, th, "Segmenter", "segment");
  const JSIntlSegmenter::What what = seg->what;
  return intlSegments(rt, rt->intlSegmentsProto, toStrVal(rt, n > 0 ? a[0] : JS_UNDEF), what);
}
inline JSVal natIntlSegmentsIter(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlSegments& s = intlThisSegments(rt, th, false, "%SegmentsPrototype%[Symbol.iterator]");
  return intlSegments(rt, rt->intlSegIterProto, s.text, s.what);
}
inline JSVal natIntlSegmentsContaining(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSIntlSegments& s = intlThisSegments(rt, th, false, "%SegmentsPrototype%.containing");
  const double at = std::trunc(n > 0 ? rt->toNumberVal(a[0]) : 0.0);
  const double wanted = std::isnan(at) ? 0.0 : at;
  if (wanted < 0 || wanted >= (double)rt->strU16Len(asPtr<JSString>(s.text)))
    return JS_UNDEF;
  if (wanted < (double)s.unit)  // most ask from the start to the end: it goes on at the last one
    s.from = s.to = s.unit = s.unitBehind = 0;
  while (wanted >= (double)s.unitBehind && intlNextSegment(s)) {
  }
  return intlSegmentData(rt, s);
}
inline JSVal natIntlSegIterNext(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSIntlSegments& s = intlThisSegments(rt, th, true, "%SegmentIteratorPrototype%.next");
  return intlNextSegment(s) ? rt->makeIterResult(intlSegmentData(rt, s), false) : rt->makeIterResult(JS_UNDEF, true);
}
