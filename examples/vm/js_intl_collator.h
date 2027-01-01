// rivr - Intl.Collator and String.prototype.localeCompare(), over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
#pragma once

struct JSIntlCollator {
  std::string locale, type;  // as resolvedOptions() gives them
  bool search = false;
  intl::Collator order;
};
static constexpr const char *kIntlUsages[] = {"sort", "search"}, *kIntlSensitivities[] = {"base", "accent", "case", "variant"};
static constexpr const char* kIntlCaseFirst[] = {"false", "lower", "upper"};

// ECMA-402 10.1.2, InitializeCollator
[[gnu::cold]] static JSIntlCollator intlCollator(JSRuntime* rt, JSVal locales, JSVal given) {
  static constexpr const char of[] = "Collator";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, locales));
  JSVal options = intlOptions(rt, given);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  OnFrame<JSIntlCollator> out(rt);
  out.search = intlNamed(rt, options, of, "usage", kIntlUsages, 0) != 0;
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);

  const std::string* const typeKey = choice.key("co");
  OnFrame<std::string> wanted(rt, typeKey ? *typeKey : std::string());
  bool fromKey = typeKey != nullptr;
  if (const JSVal v = get("collation"); v != JS_UNDEF) {
    const OnFrame<std::string> name(rt, intlToLower(strView(asPtr<JSString>(toStrVal(rt, v)))));
    if (!intlIsUValStr(name))
      rt->throwRangeError("Invalid collation : " + name);
    if (!typeKey || name != wanted) {
      const bool known = name != "standard" && name != "search" && intl::find_order(choice.locale, name) != intl::kNoOrder;
      if (known)
        wanted = std::string(name), fromKey = false;
    }
  }
  uint8_t order = intl::kNoOrder;
  if (out.search)
    order = intl::find_order(choice.locale, "search");
  else if (!wanted.empty() && wanted != "standard" && wanted != "search")
    order = intl::find_order(choice.locale, wanted);
  const bool ownType = !out.search && order != intl::kNoOrder;
  out.type = ownType ? std::string(wanted) : "default";
  if (order == intl::kNoOrder)
    order = intl::find_order(choice.locale, {});

  intl::CollationOptions o;
  const JSVal numeric = get("numeric");
  const std::string *const numericKey = choice.key("kn"), *const caseKey = choice.key("kf");
  const bool numericOfKey = numericKey && (numericKey->empty() || *numericKey == "true");
  o.numeric = numeric != JS_UNDEF ? isTruthy(numeric) : numericOfKey;
  const bool keepNumeric = numericKey && o.numeric == numericOfKey && (numericOfKey || *numericKey == "false");

  constexpr size_t kUsual = countof(kIntlCaseFirst);
  size_t byCase = intlNamed(rt, options, of, "caseFirst", kIntlCaseFirst, kUsual);
  bool keepCase = false;
  for (size_t i = 0; caseKey && i < kUsual; i++)
    if (*caseKey == kIntlCaseFirst[i] && (byCase == kUsual || byCase == i))
      byCase = i, keepCase = true;
  o.case_first = byCase == kUsual ? intl::Collator::case_first(order) : (intl::CaseFirst)byCase;

  o.sensitivity = (intl::Sensitivity)intlNamed(rt, options, of, "sensitivity", kIntlSensitivities, (size_t)intl::Sensitivity::Variant);
  const JSVal punctuation = get("ignorePunctuation");
  o.ignore_punctuation = punctuation != JS_UNDEF ? isTruthy(punctuation) : intl::Collator::ignores_punctuation(order);

  // The keys of the locale that are used, in the order of the alphabet
  if (keepNumeric)
    intlKeepKey(choice, "kn", numericOfKey ? std::string() : *numericKey);
  if (keepCase)
    intlKeepKey(choice, "kf", *caseKey);
  if (ownType && fromKey)
    intlKeepKey(choice, "co", wanted);
  out.locale = std::move(choice.tag);
  out.order = intl::Collator(order, o);
  rt->gcTop = gf.prev;
  return out;
}

static JSIntlCollator* intlThisCollator(JSRuntime* rt, JSVal th, const char* name) {
  return intlThis<JSIntlCollator, NK_INTL_COL>(rt, th, "Collator", name);
}
static JSVal natIntlColCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return intlObject<JSIntlCollator, NK_INTL_COL>(rt, rt->intlColProto, intlCollator(rt, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF));
}
static JSVal natIntlColCmpCall(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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
static JSVal natIntlColGetCompare(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  intlThisCollator(rt, th, "compare");
  JSClosure* fn = rt->newClosure(nullptr, natIntlColCmpCall, 2);
  fn->upvals[0] = rt->newUpval(th);
  return fromPtr(TAG_FUNC, fn);
}
[[gnu::cold]] static JSVal natIntlColResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlCollator* const col = intlThisCollator(rt, th, "resolvedOptions");
  const intl::CollationOptions& options = col->order.options();
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", col->locale);
  intlSetText(rt, o, "usage", kIntlUsages[col->search]);
  intlSetText(rt, o, "sensitivity", kIntlSensitivities[(size_t)options.sensitivity]);
  rt->setObjProp(o, rt->internProp("ignorePunctuation"), options.ignore_punctuation ? JS_TRUE : JS_FALSE);
  intlSetText(rt, o, "collation", col->type);
  rt->setObjProp(o, rt->internProp("numeric"), options.numeric ? JS_TRUE : JS_FALSE);
  intlSetText(rt, o, "caseFirst", kIntlCaseFirst[(size_t)options.case_first]);
  return fromPtr(TAG_OBJ, o);
}

// localeCompare() is called in loops: the order of the last locale is kept
static double intlCompareTexts(JSRuntime* rt, std::string_view a, std::string_view b, JSVal locales, JSVal options) {
  if (options != JS_UNDEF || (locales != JS_UNDEF && !isTag(locales, TAG_STR)))
    return intlCollator(rt, locales, options).order.compare(a, b);
  thread_local struct {
    std::string given;
    intl::Collator order;
  } last;
  const std::string_view given = locales == JS_UNDEF ? std::string_view() : strView(asPtr<JSString>(locales));
  if (last.given != given || (locales != JS_UNDEF && given.empty())) {
    last.order = intlCollator(rt, locales, JS_UNDEF).order;
    last.given = given;
  }
  return last.order.compare(a, b);
}
