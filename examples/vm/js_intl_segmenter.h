// rivr - Intl.Segmenter: characters, words and sentences of Unicode (UAX #29), over lib/unicode
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
#pragma once

#include "lib/unicode/graphemes.h"
#include "lib/unicode/segments.h"

static constexpr const char* kIntlGranularities[] = {"grapheme", "word", "sentence"};

[[gnu::noinline, gnu::cold]] static JSVal natIntlSegCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "Segmenter";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  const JSVal options = intlOptionsObject(rt, n > 1 ? a[1] : JS_UNDEF);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const auto what = (JSIntlSegmenter::What)intlNamed(rt, options, of, "granularity", kIntlGranularities, 0);
  return intlObject<JSIntlSegmenter, NK_INTL_SEG>(rt, rt->intlSegProto, {choice.name, what});
}
[[gnu::cold]] static JSVal natIntlSegResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const seg = intlThis<JSIntlSegmenter, NK_INTL_SEG>(rt, th, "Segmenter", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", seg->locale);
  intlSetText(rt, o, "granularity", kIntlGranularities[(size_t)seg->what]);
  return fromPtr(TAG_OBJ, o);
}

// The segment that begins where the last one ended; false at the end of the text
static bool intlNextSegment(JSIntlSegments& s) {
  const std::string_view text = strView(asPtr<JSString>(s.text));
  if (s.to >= text.size())
    return false;
  s.from = s.to;
  s.unit = s.unitBehind;
  if (s.what == JSIntlSegmenter::Words) {
    const utf8::Word word = utf8::next_word(text.data(), text.size(), s.from);
    s.to = word.to;
    s.letters = word.letters;
  } else {
    s.to = s.what == JSIntlSegmenter::Characters ? utf8::next_grapheme(text.data(), text.size(), s.from)
                                                 : utf8::next_sentence(text.data(), text.size(), s.from);
  }
  s.unitBehind += utf8::units(text.data() + s.from, s.to - s.from);
  return true;
}
// ECMA-402 19.7.1, CreateSegmentDataObject
static JSVal intlSegmentData(JSRuntime* rt, const JSIntlSegments& s) {
  JSVal roots[2] = {JS_UNDEF, s.text};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* const o = rt->newObject(0, rt->objProto);
  roots[0] = fromPtr(TAG_OBJ, o);
  intlSetText(rt, o, "segment", strView(asPtr<JSString>(s.text)).substr(s.from, s.to - s.from));
  rt->setObjProp(o, rt->internProp("index"), fromNum((double)s.unit));
  rt->setObjProp(o, rt->internProp("input"), s.text);
  if (s.what == JSIntlSegmenter::Words)
    rt->setObjProp(o, rt->internProp("isWordLike"), s.letters ? JS_TRUE : JS_FALSE);
  rt->gcTop = gf.prev;
  return roots[0];
}
// The segments of a text, and what goes over them: the same with another prototype
static JSVal intlSegments(JSRuntime* rt, JSObject* proto, JSVal text, JSIntlSegmenter::What what) {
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
static JSIntlSegments& intlThisSegments(JSRuntime* rt, JSVal th, bool iterator, const char* name) {
  auto* const s = asNativeVal<JSIntlSegments, NK_INTL_SEGMENTS>(th);
  if (!s || s->iterator != iterator)
    rt->throwTypeError("Method " + std::string(name) + " called on incompatible receiver");
  return *s;
}
static JSVal natIntlSegSegment(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* const seg = intlThis<JSIntlSegmenter, NK_INTL_SEG>(rt, th, "Segmenter", "segment");
  const JSIntlSegmenter::What what = seg->what;
  return intlSegments(rt, rt->intlSegmentsProto, toStrVal(rt, n > 0 ? a[0] : JS_UNDEF), what);
}
static JSVal natIntlSegmentsIter(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlSegments& s = intlThisSegments(rt, th, false, "%SegmentsPrototype%[Symbol.iterator]");
  return intlSegments(rt, rt->intlSegIterProto, s.text, s.what);
}
static JSVal natIntlSegmentsContaining(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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
static JSVal natIntlSegIterNext(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSIntlSegments& s = intlThisSegments(rt, th, true, "%SegmentIteratorPrototype%.next");
  return intlNextSegment(s) ? rt->makeIterResult(intlSegmentData(rt, s), false) : rt->makeIterResult(JS_UNDEF, true);
}
