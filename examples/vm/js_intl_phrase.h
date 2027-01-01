// rivr - Intl.ListFormat, RelativeTimeFormat, DisplayNames and DurationFormat, over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
#pragma once

static constexpr const char *kIntlMatchers[] = {"lookup", "best fit"}, *kIntlFallbacks[] = {"code", "none"}, *kIntlDialects[] = {"dialect", "standard"};

// ECMA-402 9.2.11, GetOptionsObject
static JSVal intlOptionsObject(JSRuntime* rt, JSVal v) {
  if (v != JS_UNDEF && !isObjectLike(v))
    rt->throwTypeError("Incorrect options information provided");
  return v;
}
template <class T, NativeKind Kind>
static T* intlThis(JSRuntime* rt, JSVal th, const char* of, const char* name) {
  T* const self = asNativeVal<T, Kind>(th);
  if (!self)
    rt->throwTypeError("Method Intl." + std::string(of) + ".prototype." + name + " called on incompatible receiver");
  return self;
}
template <class T, NativeKind Kind>
static JSVal intlObject(JSRuntime* rt, JSObject* proto, T&& made) {
  JSObject* const o = rt->newObject(0, proto);
  attachNative<T, Kind>(o, std::move(made));
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.ListFormat ---
struct JSIntlListFmt {
  std::string locale;
  intl::ListType type;
  intl::Width width;
  intl::ListFormat format;
};
[[gnu::noinline, gnu::cold]] static JSVal natIntlListCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "ListFormat";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  const JSVal options = intlOptionsObject(rt, n > 1 ? a[1] : JS_UNDEF);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const auto type = (intl::ListType)intlNamed(rt, options, of, "type", intl::kListTypeNames, 0);
  const auto width = (intl::Width)intlNamed(rt, options, of, "style", intl::kWidthNames, 0);
  return intlObject<JSIntlListFmt, NK_INTL_LIST>(rt, rt->intlListProto, {choice.name, type, width, intl::ListFormat(choice.name, choice.locale, type, width)});
}
static intl::Parts intlListText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts) {
  const auto* const lf = intlThis<JSIntlListFmt, NK_INTL_LIST>(rt, th, "ListFormat", name);
  intl::Parts out(parts);
  if (n == 0 || a[0] == JS_UNDEF)
    return out;
  const OnFrame<std::vector<JSVal>> items(rt, rt->iterableToVec(a[0]));
  for (const JSVal v : items)
    if (!isTag(v, TAG_STR))
      rt->throwTypeError("Iterable yielded a non-String value");
  const auto text = [&](size_t i) { return strView(asPtr<JSString>(items[i])); };
  lf->format.format(
      items.size(), text, [&](size_t i) { out.add(intl::Part::Element, text(i)); }, [&](std::string_view t) { out.add(intl::Part::Literal, t); });
  return out;
}
static JSVal natIntlListFormat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlListText(rt, th, "format", a, n, false).text));
}
static JSVal natIntlListFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlListText(rt, th, "formatToParts", a, n, true), false);
}
[[gnu::cold]] static JSVal natIntlListResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const lf = intlThis<JSIntlListFmt, NK_INTL_LIST>(rt, th, "ListFormat", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", lf->locale);
  intlSetText(rt, o, "type", intl::kListTypeNames[(size_t)lf->type]);
  intlSetText(rt, o, "style", intl::kWidthNames[(size_t)lf->width]);
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.RelativeTimeFormat ---
struct JSIntlRelTimeFmt {
  std::string locale;
  intl::RelativeFormat format;
};
static constexpr const char* kIntlNumeric[] = {"always", "auto"};
[[gnu::noinline, gnu::cold]] static JSVal natIntlRtfCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "RelativeTimeFormat";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  JSVal options = intlOptions(rt, n > 1 ? a[1] : JS_UNDEF);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const size_t system = intlSystem(rt, options, choice);
  const auto width = (intl::Width)intlNamed(rt, options, of, "style", intl::kWidthNames, 0);
  const bool words = intlNamed(rt, options, of, "numeric", kIntlNumeric, 0) != 0;
  rt->gcTop = gf.prev;
  intl::RelativeFormat format(choice.name, choice.locale, width, words, system);
  return intlObject<JSIntlRelTimeFmt, NK_INTL_RTF>(rt, rt->intlRtfProto, {std::move(choice.tag), std::move(format)});
}
static intl::Parts intlRelativeText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts) {
  const auto* const rtf = intlThis<JSIntlRelTimeFmt, NK_INTL_RTF>(rt, th, "RelativeTimeFormat", name);
  const double value = n > 0 ? rt->toNumberVal(a[0]) : std::nan("");
  const JSVal given = toStrVal(rt, n > 1 ? a[1] : JS_UNDEF);
  const std::string_view unit = strView(asPtr<JSString>(given));
  if (!std::isfinite(value))
    rt->throwRangeError("Invalid time value");
  const size_t found = intl::find_relative_unit(unit);
  if (found == intl::kNone)
    rt->throwRangeError("Invalid unit argument for " + std::string(name) + "() '" + std::string(unit) + "'");
  intl::Parts out(parts);
  rtf->format.format(value, found, out);
  return out;
}
static JSVal natIntlRtfFormat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlRelativeText(rt, th, "format", a, n, false).text));
}
static JSVal natIntlRtfFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlRelativeText(rt, th, "formatToParts", a, n, true), false, intl::data::kRelativeUnits);
}
[[gnu::cold]] static JSVal natIntlRtfResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const rtf = intlThis<JSIntlRelTimeFmt, NK_INTL_RTF>(rt, th, "RelativeTimeFormat", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", rtf->locale);
  intlSetText(rt, o, "style", intl::kWidthNames[(size_t)rtf->format.width()]);
  intlSetText(rt, o, "numeric", kIntlNumeric[rtf->format.words()]);
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[rtf->format.system()].name);
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.DisplayNames ---
struct JSIntlDisplayNames {
  std::string locale;
  intl::DisplayNames names;
  bool code;  // is given if there is no name
};
[[gnu::noinline, gnu::cold]] static JSVal natIntlDispCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "DisplayNames";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  if (n < 2 || a[1] == JS_UNDEF)
    rt->throwTypeError("Cannot convert undefined or null to object");
  const JSVal options = intlOptionsObject(rt, a[1]);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const auto width = (intl::Width)intlNamed(rt, options, of, "style", intl::kWidthNames, 0);
  const size_t type = intlNamed(rt, options, of, "type", intl::kNameTypeNames, intl::kNone);
  if (type == intl::kNone)
    rt->throwTypeError("Required option \"type\" must not be undefined");
  const bool code = intlNamed(rt, options, of, "fallback", kIntlFallbacks, 0) == 0;
  const bool dialects = intlNamed(rt, options, of, "languageDisplay", kIntlDialects, 0) == 0;
  return intlObject<JSIntlDisplayNames, NK_INTL_DISP>(rt, rt->intlDispProto, {choice.name, intl::DisplayNames(choice.locale, (intl::NameType)type, width, dialects), code});
}
// ECMA-402 12.5.1, CanonicalCodeForDisplayNames; false if it is none
static bool intlCanonicalCode(intl::NameType type, std::string& code) {
  const auto all = [&](auto&& wanted) { return std::all_of(code.begin(), code.end(), wanted); };
  const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  const auto upper = [&] {
    for (char& c : code)
      if (c >= 'a' && c <= 'z')
        c = (char)(c - 32);
  };
  switch (type) {
  case intl::NameType::Language: {
    JSIntlLocale parsed;
    if (!parseBcp47Locale(code, parsed) || parsed.tag != parsed.baseName)
      return false;
    code = parsed.baseName;
    return true;
  }
  case intl::NameType::Region:
    if (!(code.size() == 2 && all(letter)) && !(code.size() == 3 && all(digit)))
      return false;
    upper();
    return true;
  case intl::NameType::Script:
    if (code.size() != 4 || !all(letter))
      return false;
    code = intlToLower(code);
    code[0] = (char)(code[0] - 32);
    return true;
  case intl::NameType::Currency:
    if (code.size() != 3 || !all(letter))
      return false;
    upper();
    return true;
  case intl::NameType::Calendar:
    if (!intlIsUValStr(code))
      return false;
    code = intl::canonical_value("ca", intlToLower(code));
    return true;
  case intl::NameType::DateTimeField:
    return intl::each_text(intl::data::kDateFields, [&](size_t, std::string_view name) { return name == code; });
  }
  return false;
}
static JSVal natIntlDispOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* const dn = intlThis<JSIntlDisplayNames, NK_INTL_DISP>(rt, th, "DisplayNames", "of");
  const JSVal given = toStrVal(rt, n > 0 ? a[0] : JS_UNDEF);
  OnFrame<std::string> code(rt, strView(asPtr<JSString>(given)));
  if (!intlCanonicalCode(dn->names.type(), code))
    rt->throwRangeError("Invalid argument to Intl.DisplayNames.prototype.of");
  const std::string name = dn->names.of(code);
  return name.empty() && !dn->code ? JS_UNDEF : fromPtr(TAG_STR, rt->newString(name.empty() ? code : name));
}
[[gnu::cold]] static JSVal natIntlDispResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const dn = intlThis<JSIntlDisplayNames, NK_INTL_DISP>(rt, th, "DisplayNames", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", dn->locale);
  intlSetText(rt, o, "style", intl::kWidthNames[(size_t)dn->names.width()]);
  intlSetText(rt, o, "type", intl::kNameTypeNames[(size_t)dn->names.type()]);
  intlSetText(rt, o, "fallback", kIntlFallbacks[!dn->code]);
  if (dn->names.type() == intl::NameType::Language)
    intlSetText(rt, o, "languageDisplay", kIntlDialects[!dn->names.dialects()]);
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.DurationFormat ---
struct JSIntlDurationFmt {
  std::string locale;
  size_t style;
  intl::DurationFormat format;
};
static constexpr const char *kIntlDurationStyles[] = {"long", "short", "narrow", "digital"}, *kIntlUnitStyles[] = {"long", "short", "narrow", "numeric", "2-digit"},
                            *kIntlDisplays[] = {"auto", "always"};
[[gnu::noinline, gnu::cold]] static JSVal natIntlDurCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "DurationFormat";
  using S = intl::DurationOptions::Style;
  enum : size_t { Long,
                  Short,
                  Narrow,
                  Digital };
  enum : size_t { Hours = 4,
                  Minutes,
                  Seconds,
                  Milliseconds,
                  Microseconds,
                  Nanoseconds };
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  const JSVal options = intlOptionsObject(rt, n > 1 ? a[1] : JS_UNDEF);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  intl::DurationOptions o;
  o.system = intlSystem(rt, options, choice);
  const size_t base = intlNamed(rt, options, of, "style", kIntlDurationStyles, Short);
  const auto numeric = [](S s) { return s == S::Numeric || s == S::TwoDigit; };
  S last = S::Long;
  bool any = false;  // whether there is a last one
  for (size_t i = 0; i < intl::kDurationUnits; i++) {
    const OnFrame<std::string> name(rt, std::string(intl::kDurationUnitNames[i]) + "s");
    const size_t given = intlNamed(rt, options, of, name.c_str(), kIntlUnitStyles, intl::kNone);
    if (given != intl::kNone && (i < Hours ? given > Narrow : i > Seconds && (S)given == S::TwoDigit))
      rt->throwRangeError("Value " + std::string(kIntlUnitStyles[given]) + " out of range for Intl.DurationFormat options property " + name);
    bool always = given != intl::kNone;
    S style = (S)given;
    if (given == intl::kNone && base == Digital) {
      style = i < Hours ? S::Short : S::Numeric;
      always = i >= Hours && i <= Seconds;
    } else if (given == intl::kNone) {
      const bool follows = any && (numeric(last) || last == S::Fractional);
      style = follows ? S::Numeric : (S)base;
      always = follows && (i == Minutes || i == Seconds);
    }
    if (style == S::Numeric && i >= Milliseconds) {
      style = S::Fractional;
      always = false;
    }
    always = intlNamed(rt, options, of, (name + "Display").c_str(), kIntlDisplays, always) != 0;
    if ((always && style == S::Fractional) || (any && last == S::Fractional && style != S::Fractional) ||
        (any && numeric(last) && !numeric(style) && style != S::Fractional))
      rt->throwRangeError("Invalid option : " + name);
    if ((i == Minutes || i == Seconds) && any && numeric(last))
      style = S::TwoDigit;
    o.units[i] = {style, always};
    if (i >= Hours && i <= Microseconds) {
      last = style;
      any = true;
    }
  }
  o.fraction_digits = intlNumberOption(rt, options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp("fractionalDigits")), "fractionalDigits", 0, 9, -1);
  intl::DurationFormat format(choice.name, choice.locale, o, base == Digital ? intl::Width::Short : (intl::Width)base);
  return intlObject<JSIntlDurationFmt, NK_INTL_DUR>(rt, rt->intlDurProto, {std::move(choice.tag), base, std::move(format)});
}
// ECMA-402 13.5.3, ToDurationRecord
static intl::Duration intlDuration(JSRuntime* rt, JSVal v) {
  intl::Duration out = {};
  if (isTag(v, TAG_STR)) {
    const std::string_view text = strView(asPtr<JSString>(v));
    if (!intl::parse_duration(text, out))
      rt->throwRangeError("Invalid time value");
    return out;
  }
  if (!isObjectLike(v))
    rt->throwTypeError("Invalid duration");
  static constexpr uint8_t kOrder[] = {3, 4, 8, 7, 5, 1, 9, 6, 2, 0};  // that of the alphabet
  bool any = false;
  for (const size_t i : kOrder) {
    const JSVal field = rt->getProp(v, rt->internProp(std::string(intl::kDurationUnitNames[i]) + "s"));
    if (field == JS_UNDEF)
      continue;
    any = true;
    out[i] = rt->toNumberVal(field);
    if (!std::isfinite(out[i]) || std::trunc(out[i]) != out[i])
      rt->throwRangeError("Invalid time value");
  }
  if (!any)
    rt->throwTypeError("Invalid duration");
  if (!intl::is_valid(out))
    rt->throwRangeError("Invalid time value");
  return out;
}
static intl::Parts intlDurationText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts) {
  const auto* const df = intlThis<JSIntlDurationFmt, NK_INTL_DUR>(rt, th, "DurationFormat", name);
  intl::Parts out(parts);
  df->format.format(intlDuration(rt, n > 0 ? a[0] : JS_UNDEF), out);
  return out;
}
static JSVal natIntlDurFormat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlDurationText(rt, th, "format", a, n, false).text));
}
static JSVal natIntlDurFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  static constexpr char kUnits[] = "year\0month\0week\0day\0hour\0minute\0second\0millisecond\0microsecond\0nanosecond\0";
  return intlPartsArray(rt, intlDurationText(rt, th, "formatToParts", a, n, true), false, kUnits);
}
[[gnu::cold]] static JSVal natIntlDurResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const df = intlThis<JSIntlDurationFmt, NK_INTL_DUR>(rt, th, "DurationFormat", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", df->locale);
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[df->format.system].name);
  intlSetText(rt, o, "style", kIntlDurationStyles[df->style]);
  for (size_t i = 0; i < intl::kDurationUnits; i++) {
    const auto& unit = df->format.units[i];
    const std::string name = std::string(intl::kDurationUnitNames[i]) + "s";
    intlSetText(rt, o, name.c_str(), unit.style == intl::DurationOptions::Style::Fractional ? "numeric" : kIntlUnitStyles[(size_t)unit.style]);
    intlSetText(rt, o, (name + "Display").c_str(), kIntlDisplays[unit.always]);
  }
  if (df->format.fraction_digits >= 0)
    rt->setObjProp(o, rt->internProp("fractionalDigits"), fromNum(df->format.fraction_digits));
  return fromPtr(TAG_OBJ, o);
}
