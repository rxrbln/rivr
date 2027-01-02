// rivr - Intl.NumberFormat, Intl.PluralRules and toLocaleString() of numbers, over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

// ECMA-402 9.2.7, ResolveLocale: the first of the locales that is known
struct IntlChoice {
  std::string name, tag;  // in the data, and as resolvedOptions() gives it
  intl::Locale locale = intl::kRoot;
  std::vector<std::pair<std::string, std::string>> keys;  // of its extension -u-

  const std::string* key(std::string_view wanted) const {
    for (const auto& [name_, value] : keys)
      if (name_ == wanted)
        return &value;
    return nullptr;
  }
};
[[gnu::cold]] IntlChoice intlChooseNew(JSRuntime* rt, JSVal locales);

IntlChoice intlChoose(JSRuntime* rt, JSVal locales);
inline const intl::NumberFormat& intlKnownFormat(const IntlChoice& choice, const intl::NumberOptions& options) {
  thread_local std::vector<intl::NumberFormat> known;
  static constexpr size_t kKept = 8;
  for (size_t i = 0; i < known.size(); i++)
    if (known[i].name() == choice.name && known[i].options() == options)
      return known[i];
  if (known.size() == kKept)
    known.erase(known.begin());
  return known.emplace_back(choice.name, choice.locale, options);
}

// An option that is one of some names; gives its index
template <size_t N>
size_t intlNamed(JSRuntime* rt, JSVal options, const char* of, const char* name, const char* const (&names)[N], size_t fallback) {
  const JSVal v = options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name));
  if (v == JS_UNDEF)
    return fallback;
  const JSVal text = toStrVal(rt, v);
  const std::string_view given = strView(asPtr<JSString>(text));
  for (size_t i = 0; i < N; i++)
    if (given == names[i] && !given.empty())
      return i;
  rt->throwRangeError("Value " + std::string(given) + " out of range for Intl." + of + " options property " + name);
}
inline JSVal intlOptions(JSRuntime* rt, JSVal v) {
  if (v == JS_NULL)
    rt->throwTypeError("Cannot convert undefined or null to object");
  return v == JS_UNDEF || isObjectLike(v) ? v : rt->boxPrimitive(v);
}
size_t intlSystem(JSRuntime* rt, JSVal options, IntlChoice& choice);

inline constexpr const char* kIntlPriorities[] = {"auto", "morePrecision", "lessPrecision"};
inline constexpr const char* kIntlTrailing[] = {"auto", "stripIfInteger"};

inline int intlNumberOption(JSRuntime* rt, JSVal v, const char* name, int lo, int hi, int fallback) {
  if (v == JS_UNDEF)
    return fallback;
  const double d = rt->toNumberVal(v);
  if (!(d >= lo && d <= hi))
    rt->throwRangeError(std::string(name) + " value is out of range.");
  return (int)d;
}
[[gnu::cold]] void intlReadDigits(JSRuntime* rt, JSVal options, const char* of, intl::Digits& d, int least, int most, bool compact);
inline void intlSetNumber(JSRuntime* rt, JSObject* o, const char* name, int v) { createDataProp(*rt, o, rt->internProp(name), fromNum(v)); }
inline void intlSetDigits(JSRuntime* rt, JSObject* o, const intl::Digits& d) {
  using Type = intl::Digits::Type;
  intlSetNumber(rt, o, "minimumIntegerDigits", d.min_integer);
  if (d.type != Type::Significant) {
    intlSetNumber(rt, o, "minimumFractionDigits", d.min_fraction);
    intlSetNumber(rt, o, "maximumFractionDigits", d.max_fraction);
  }
  if (d.type != Type::Fraction) {
    intlSetNumber(rt, o, "minimumSignificantDigits", d.min_significant);
    intlSetNumber(rt, o, "maximumSignificantDigits", d.max_significant);
  }
}
inline void intlSetRounding(JSRuntime* rt, JSObject* o, const intl::Digits& d) {
  using Type = intl::Digits::Type;
  intlSetNumber(rt, o, "roundingIncrement", (int)d.increment);
  intlSetText(rt, o, "roundingMode", intl::kRoundingNames[(size_t)d.mode]);
  intlSetText(rt, o, "roundingPriority", kIntlPriorities[d.type == Type::More ? 1 : d.type == Type::Less ? 2
                                                                                                         : 0]);
  intlSetText(rt, o, "trailingZeroDisplay", kIntlTrailing[d.strip_zeros]);
}

intl::Decimal intlDecimal(JSRuntime* rt, JSVal v);

JSVal intlPartsArray(JSRuntime* rt, const intl::Parts& parts, bool ofRange, const char* units = nullptr);

const intl::NumberFormat& intlNumberFormat(JSRuntime* rt, IntlChoice& choice, JSVal given, std::string& unit);

inline JSVal intlNumberText(JSRuntime* rt, const intl::NumberFormat& nf, intl::Decimal number) {
  intl::Parts out(false);
  nf.format(std::move(number), out);
  return fromPtr(TAG_STR, rt->newString(out.text));
}
inline JSIntlNumFmt* intlThisNumber(JSRuntime* rt, JSVal th, const char* name) {
  auto* const nf = asNativeVal<JSIntlNumFmt, NK_INTL_NUM>(th);
  if (!nf)
    rt->throwTypeError("Method Intl.NumberFormat.prototype." + std::string(name) + " called on incompatible receiver");
  return nf;
}
inline JSVal natIntlNumFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* nf = intlThisNumber(rt, th, "formatToParts");
  intl::Parts out(true);
  nf->format.format(intlDecimal(rt, n > 0 ? a[0] : JS_UNDEF), out);
  return intlPartsArray(rt, out, false);
}
inline intl::Parts intlNumberRange(JSRuntime* rt, const JSIntlNumFmt& nf, const JSVal* a, u32 n, bool parts) {
  if (n < 2 || a[0] == JS_UNDEF || a[1] == JS_UNDEF)
    rt->throwTypeError("start or end is undefined");
  OnFrame<intl::Decimal> from(rt, intlDecimal(rt, a[0])), to(rt, intlDecimal(rt, a[1]));
  if (from.kind == intl::Decimal::Kind::Nan || to.kind == intl::Decimal::Kind::Nan)
    rt->throwRangeError("Invalid argument");
  intl::Parts out(parts);
  nf.format.format_range(std::move(from), std::move(to), out);
  return out;
}
inline JSVal natIntlNumFormatRange(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlNumberRange(rt, *intlThisNumber(rt, th, "formatRange"), a, n, false).text));
}
inline JSVal natIntlNumFormatRangeToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlNumberRange(rt, *intlThisNumber(rt, th, "formatRangeToParts"), a, n, true), true);
}
inline JSVal natIntlNumFmtCall(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const auto* nf = intlThisNumber(rt, rt->curNativeCl->upvals[0]->val, "format");
  return intlNumberText(rt, nf->format, intlDecimal(rt, n > 0 ? a[0] : JS_UNDEF));
}
inline JSVal natIntlNumGetFormat(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  th = intlUnwrap<JSIntlNumFmt, NK_INTL_NUM>(rt, th, rt->intlNumProto);
  return intlBound(rt, th, intlThisNumber(rt, th, "format")->bound, natIntlNumFmtCall, 1);
}
[[gnu::noinline, gnu::cold]] JSVal natIntlNumResolved(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natIntlNumFmtCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
inline JSVal intlToLocaleString(JSRuntime* rt, intl::Decimal number, const JSVal* a, u32 n) {
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  OnFrame<std::string> unit(rt);
  return intlNumberText(rt, intlNumberFormat(rt, choice, n > 1 ? a[1] : JS_UNDEF, unit), std::move(number));
}
inline JSVal natNumToLocaleString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlToLocaleString(rt, intl::Decimal(thisNumberValue(rt, th)), a, n);
}

// --- Intl.PluralRules ---
inline JSIntlPluralRules* intlThisPlural(JSRuntime* rt, JSVal th, const char* name) {
  auto* const pr = asNativeVal<JSIntlPluralRules, NK_INTL_PLUR>(th);
  if (!pr)
    rt->throwTypeError("Method Intl.PluralRules.prototype." + std::string(name) + " called on incompatible receiver");
  return pr;
}
inline JSVal natIntlPluralSelect(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* pr = intlThisPlural(rt, th, "select");
  return fromPtr(TAG_STR, rt->newString(intl::kPluralNames[(size_t)pr->format.plural_of(intlDecimal(rt, n > 0 ? a[0] : JS_UNDEF), pr->rules)]));
}
inline JSVal natIntlPluralSelectRange(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* pr = intlThisPlural(rt, th, "selectRange");
  if (n < 2 || a[0] == JS_UNDEF || a[1] == JS_UNDEF)
    rt->throwTypeError("startRange or endRange cannot be undefined");
  OnFrame<intl::Decimal> from(rt, intlDecimal(rt, a[0])), to(rt, intlDecimal(rt, a[1]));
  if (from.kind == intl::Decimal::Kind::Nan || to.kind == intl::Decimal::Kind::Nan)
    rt->throwRangeError("Invalid range");
  const auto of = [&](const intl::Decimal& v) { return pr->format.plural_of(v, pr->rules); };
  return fromPtr(TAG_STR, rt->newString(intl::kPluralNames[(size_t)intl::plural_range(pr->name, of(from), of(to))]));
}
JSVal natIntlPluralResolved(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natIntlPluralCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::cold]] JSVal natIntlSupportedLocalesOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
