// rivr - Intl.Collator and String.prototype.localeCompare(), over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

struct JSIntlCollator {
  std::string locale, type;  // as resolvedOptions() gives them
  bool search = false;
  intl::Collator order;
};
inline constexpr const char *kIntlUsages[] = {"sort", "search"}, *kIntlSensitivities[] = {"base", "accent", "case", "variant"};
inline constexpr const char* kIntlCaseFirst[] = {"false", "lower", "upper"};

[[gnu::cold]] JSIntlCollator intlCollator(JSRuntime* rt, JSVal locales, JSVal given);

inline JSIntlCollator* intlThisCollator(JSRuntime* rt, JSVal th, const char* name) {
  return intlThis<JSIntlCollator, NK_INTL_COL>(rt, th, "Collator", name);
}
inline JSVal natIntlColCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return intlObject<JSIntlCollator, NK_INTL_COL>(rt, rt->intlColProto, intlCollator(rt, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF));
}
inline JSVal natIntlColCmpCall(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSIntlCollator* const col = asNativeVal<JSIntlCollator, NK_INTL_COL>(rt->curNativeCl->upvals[0]->val);
  JSVal text[2] = {n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF};
  if (!isTag(text[0], TAG_STR) || !isTag(text[1], TAG_STR)) {
    GcFrame gf{rt->gcTop, text, 2};
    rt->gcTop = &gf;
    for (JSVal& v : text)
      v = toStrVal(rt, v);
    rt->gcTop = gf.prev;
  }
  return fromNum(col->order.compare(strView(asPtr<JSString>(text[0])), strView(asPtr<JSString>(text[1]))));
}
inline JSVal natIntlColGetCompare(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  intlThisCollator(rt, th, "compare");
  JSClosure* fn = rt->newClosure(nullptr, natIntlColCmpCall, 2);
  fn->upvals[0] = rt->newUpval(th);
  return fromPtr(TAG_FUNC, fn);
}
[[gnu::cold]] JSVal natIntlColResolved(JSRuntime* rt, JSVal th, const JSVal*, u32);

double intlCompareTexts(JSRuntime* rt, std::string_view a, std::string_view b, JSVal locales, JSVal options);
