// rivr - Intl.NumberFormat, Intl.PluralRules and toLocaleString() of numbers, over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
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
[[gnu::cold]] static IntlChoice intlChooseNew(JSRuntime* rt, JSVal locales) {
  IntlChoice out;
  if (locales != JS_UNDEF)
    for (const std::string& tag : canonicalizeLocaleList(rt, locales)) {
      JSIntlLocale parsed;
      if (!parseBcp47Locale(tag, parsed))
        continue;
      std::string_view name = parsed.baseName;
      out.locale = intl::best_available(name);
      if (name.empty())
        continue;
      out.name = out.tag = name;
      out.keys = std::move(parsed.uKeys);
      return out;
    }
  std::string_view name = "en-US";
  out.locale = intl::best_available(name);
  out.name = out.tag = name;
  return out;
}

// toLocaleString() is called in loops: the choice for the last text is kept, and the formats that were made last
static IntlChoice intlChoose(JSRuntime* rt, JSVal locales) {
  thread_local struct {
    std::string given;
    IntlChoice choice;
    bool used = false;
  } last;
  if (locales != JS_UNDEF && !isTag(locales, TAG_STR))
    return intlChooseNew(rt, locales);
  const std::string_view given = locales == JS_UNDEF ? std::string_view() : strView(asPtr<JSString>(locales));
  if (!last.used || last.given != given || (locales != JS_UNDEF && given.empty())) {
    IntlChoice made = intlChooseNew(rt, locales);
    last.given = given;
    last.choice = std::move(made);
    last.used = true;
  }
  return last.choice;
}
static const intl::NumberFormat& intlKnownFormat(const IntlChoice& choice, const intl::NumberOptions& options) {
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
static size_t intlNamed(JSRuntime* rt, JSVal options, const char* of, const char* name, const char* const (&names)[N], size_t fallback) {
  const JSVal v = options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name));
  if (v == JS_UNDEF)
    return fallback;
  const JSVal text = toStrVal(rt, v);
  const std::string_view given = strView(asPtr<JSString>(text));
  for (size_t i = 0; i < N; i++)
    if (given == names[i])
      return i;
  rt->throwRangeError("Value " + std::string(given) + " out of range for Intl." + of + " options property " + name);
}
static JSVal intlOptions(JSRuntime* rt, JSVal v) {
  if (v == JS_NULL)
    rt->throwTypeError("Cannot convert undefined or null to object");
  return v == JS_UNDEF || isObjectLike(v) ? v : rt->boxPrimitive(v);
}
// The numbering system: an option goes before the extension of the locale, which is kept only if it is used
static size_t intlSystem(JSRuntime* rt, JSVal options, IntlChoice& choice) {
  size_t wanted = intl::kNone;
  const JSVal v = options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp("numberingSystem"));
  if (v != JS_UNDEF) {
    const std::string_view given = strView(asPtr<JSString>(toStrVal(rt, v)));
    if (!intlIsUValStr(given))
      rt->throwRangeError("Invalid numberingSystem : " + std::string(given));
    wanted = intl::find_system(intlToLower(given));
  }
  const std::string* const key = choice.key("nu");
  const size_t own = key ? intl::find_system(*key) : intl::kNone;
  if (own != intl::kNone && (wanted == intl::kNone || wanted == own))
    choice.tag += "-u-nu-" + *key;
  return wanted != intl::kNone ? wanted : own != intl::kNone ? own
                                                             : intl::default_system(choice.locale);
}

static constexpr const char* kIntlPriorities[] = {"auto", "morePrecision", "lessPrecision"};
static constexpr const char* kIntlTrailing[] = {"auto", "stripIfInteger"};

static int intlNumberOption(JSRuntime* rt, JSVal v, const char* name, int lo, int hi, int fallback) {
  if (v == JS_UNDEF)
    return fallback;
  const double d = rt->toNumberVal(v);
  if (!(d >= lo && d <= hi))
    rt->throwRangeError(std::string(name) + " value is out of range.");
  return (int)d;
}
// ECMA-402 16.1.3, SetNumberFormatDigitOptions
[[gnu::cold]] static void intlReadDigits(JSRuntime* rt, JSVal options, const char* of, intl::Digits& d, int least, int most, bool compact) {
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  d.min_integer = intlNumberOption(rt, get("minimumIntegerDigits"), "minimumIntegerDigits", 1, 21, 1);
  const JSVal minFraction = get("minimumFractionDigits"), maxFraction = get("maximumFractionDigits");
  const JSVal minSignificant = get("minimumSignificantDigits"), maxSignificant = get("maximumSignificantDigits");
  d.increment = (unsigned)intlNumberOption(rt, get("roundingIncrement"), "roundingIncrement", 1, 5000, 1);
  static constexpr unsigned kIncrements[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000};
  if (std::find(std::begin(kIncrements), std::end(kIncrements), d.increment) == std::end(kIncrements))
    rt->throwRangeError("roundingIncrement value is out of range.");
  d.mode = (intl::Rounding)intlNamed(rt, options, of, "roundingMode", intl::kRoundingNames, (size_t)intl::Rounding::HalfExpand);
  const size_t priority = intlNamed(rt, options, of, "roundingPriority", kIntlPriorities, 0);
  d.strip_zeros = intlNamed(rt, options, of, "trailingZeroDisplay", kIntlTrailing, 0) != 0;
  if (d.increment != 1)
    most = least;
  using Type = intl::Digits::Type;
  const bool hasSignificant = minSignificant != JS_UNDEF || maxSignificant != JS_UNDEF, hasFraction = minFraction != JS_UNDEF || maxFraction != JS_UNDEF;
  const bool significant = priority != 0 || hasSignificant, fraction = priority != 0 || (!significant && (hasFraction || !compact));
  if (significant && hasSignificant) {
    d.min_significant = intlNumberOption(rt, minSignificant, "minimumSignificantDigits", 1, 21, 1);
    d.max_significant = intlNumberOption(rt, maxSignificant, "maximumSignificantDigits", d.min_significant, 21, 21);
  }
  if (fraction && hasFraction) {
    const int from = intlNumberOption(rt, minFraction, "minimumFractionDigits", 0, 100, -1);
    const int to = intlNumberOption(rt, maxFraction, "maximumFractionDigits", 0, 100, -1);
    if (from >= 0 && to >= 0 && from > to)
      rt->throwRangeError("maximumFractionDigits value is out of range.");
    d.min_fraction = from >= 0 ? from : std::min(least, to);
    d.max_fraction = to >= 0 ? to : std::max(most, from);
  } else {
    d.min_fraction = least;
    d.max_fraction = most;
  }
  if (!significant && !fraction) {
    d.min_fraction = d.max_fraction = 0;
    d.max_significant = 2;
  }
  d.type = priority == 1 || (!significant && !fraction) ? Type::More : priority == 2 ? Type::Less
                                                                   : hasSignificant  ? Type::Significant
                                                                                     : Type::Fraction;
  if (d.increment != 1) {
    if (d.type != Type::Fraction)
      rt->throwTypeError("roundingIncrement value is invalid.");
    if (d.max_fraction != d.min_fraction)
      rt->throwRangeError("roundingIncrement value is out of range.");
  }
}
static void intlSetNumber(JSRuntime* rt, JSObject* o, const char* name, int v) { rt->setObjProp(o, rt->internProp(name), fromNum(v)); }
static void intlSetDigits(JSRuntime* rt, JSObject* o, const intl::Digits& d) {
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
static void intlSetRounding(JSRuntime* rt, JSObject* o, const intl::Digits& d) {
  using Type = intl::Digits::Type;
  intlSetNumber(rt, o, "roundingIncrement", (int)d.increment);
  intlSetText(rt, o, "roundingMode", intl::kRoundingNames[(size_t)d.mode]);
  intlSetText(rt, o, "roundingPriority", kIntlPriorities[d.type == Type::More ? 1 : d.type == Type::Less ? 2
                                                                                                         : 0]);
  intlSetText(rt, o, "trailingZeroDisplay", kIntlTrailing[d.strip_zeros]);
}

// ECMA-402 16.5.16, ToIntlMathematicalValue: strings and BigInts keep all their digits
static intl::Decimal intlDecimal(JSRuntime* rt, JSVal v) {
  v = rt->toPrimitive(v, "number");
  if (isBigInt(v)) {
    const VmBigInt big = bigFromVal(v);
    const std::string digits = big.toStr();
    return intl::Decimal(std::string_view(digits).substr(big.neg), big.neg);
  }
  const double d = rt->toNumberVal(v);
  if (!isTag(v, TAG_STR) || !std::isfinite(d) || d == 0.0)
    return intl::Decimal(d);
  std::string_view text = strView(asPtr<JSString>(v));
  const size_t from = text.find_first_of("+-.0123456789"), to = text.find_last_of(".0123456789");
  if (from == text.npos || text.find_first_of("xXoObB") != text.npos)
    return intl::Decimal(d);
  text = text.substr(from, to + 1 - from);
  const bool minus = text[0] == '-';
  if (minus || text[0] == '+')
    text.remove_prefix(1);
  const size_t e = std::min(text.find_first_of("eE"), text.size());
  int exponent = 0;
  if (e < text.size())
    std::from_chars(text.data() + e + (text[e + 1] == '+' ? 2 : 1), text.data() + text.size(), exponent);
  return intl::Decimal(text.substr(0, e), minus, exponent);
}

// `units` are the names, with \0 behind each, for the numbers that parts belong to
static JSVal intlPartsArray(JSRuntime* rt, const intl::Parts& parts, bool ofRange, const char* units = nullptr) {
  static constexpr const char* kSources[] = {"shared", "startRange", "endRange"};
  JSArray* out = rt->newArray(0);
  JSVal root = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  size_t from = 0;
  for (const intl::Parts::Entry& e : parts.list) {
    JSObject* const o = rt->newObject(0, rt->objProto);
    rt->arrAppend(out, fromPtr(TAG_OBJ, o));
    intlSetText(rt, o, "type", intl::kPartNames[(size_t)e.part]);
    intlSetText(rt, o, "value", std::string_view(parts.text).substr(from, e.end - from));
    if (ofRange)
      intlSetText(rt, o, "source", kSources[(size_t)e.source]);
    if (units && e.unit >= 0) {
      const char* name = units;
      for (int i = 0; i < e.unit; i++)
        name += std::strlen(name) + 1;
      intlSetText(rt, o, "unit", name);
    }
    from = e.end;
  }
  rt->gcTop = gf.prev;
  return root;
}

// Reads the options; `unit` is the name of theirs
static const intl::NumberFormat& intlNumberFormat(JSRuntime* rt, IntlChoice& choice, JSVal given, std::string& unit) {
  static constexpr const char of[] = "NumberFormat";
  JSVal options = intlOptions(rt, given);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  static constexpr const char *kMatchers[] = {"lookup", "best fit"}, *kSigns[] = {"standard", "accounting"};
  intlNamed(rt, options, of, "localeMatcher", kMatchers, 1);
  OnFrame<intl::NumberOptions> o(rt);
  o.system = intlSystem(rt, options, choice);
  o.style = (intl::Style)intlNamed(rt, options, of, "style", intl::kStyleNames, 0);
  if (const JSVal v = get("currency"); v != JS_UNDEF) {
    const std::string_view code = strView(asPtr<JSString>(toStrVal(rt, v)));
    if (code.size() != 3 || !intlAllAlpha(code))
      rt->throwRangeError("Invalid currency code : " + std::string(code));
    o.currency = intlToUpper(code);
  } else if (o.style == intl::Style::Currency) {
    rt->throwTypeError("Currency code is required with currency style.");
  }
  o.currency_display = (intl::CurrencyDisplay)intlNamed(rt, options, of, "currencyDisplay", intl::kCurrencyDisplayNames, 0);
  o.accounting = intlNamed(rt, options, of, "currencySign", kSigns, 0) != 0;
  if (const JSVal v = get("unit"); v != JS_UNDEF) {
    const std::string_view name = strView(asPtr<JSString>(toStrVal(rt, v)));
    o.unit = intl::find_unit(name);
    if (!o.unit)
      rt->throwRangeError("Invalid unit argument for Intl.NumberFormat() '" + std::string(name) + "'");
    unit = name;
  } else if (o.style == intl::Style::Unit) {
    rt->throwTypeError("Invalid unit argument for Intl.NumberFormat() ''");
  }
  static constexpr const char* kUnitDisplays[] = {"short", "narrow", "long"};
  static constexpr intl::Width kWidths[] = {intl::Width::Short, intl::Width::Narrow, intl::Width::Long};
  o.unit_width = kWidths[intlNamed(rt, options, of, "unitDisplay", kUnitDisplays, 0)];
  o.notation = (intl::Notation)intlNamed(rt, options, of, "notation", intl::kNotationNames, 0);
  const bool compact = o.notation == intl::Notation::Compact, currency = o.style == intl::Style::Currency && o.notation == intl::Notation::Standard;
  const int ofCurrency = currency ? intl::currency_digits(o.currency) : 0;
  intlReadDigits(rt, options, of, o, ofCurrency, currency ? ofCurrency : o.style == intl::Style::Percent ? 0
                                                                                                         : 3,
                 compact);
  static constexpr const char* kCompactDisplays[] = {"short", "long"};
  o.compact_width = intlNamed(rt, options, of, "compactDisplay", kCompactDisplays, 0) ? intl::Width::Long : intl::Width::Short;
  const intl::Grouping usual = compact ? intl::Grouping::Min2 : intl::Grouping::Auto;
  const JSVal grouping = get("useGrouping");
  if (grouping == JS_TRUE) {
    o.grouping = intl::Grouping::Always;
  } else if (grouping != JS_UNDEF && !isTruthy(grouping)) {
    o.grouping = intl::Grouping::Never;
  } else {
    static constexpr const char* kGroupings[] = {"min2", "auto", "always", "true", "false"};
    const intl::Grouping values[] = {intl::Grouping::Min2, intl::Grouping::Auto, intl::Grouping::Always, usual, usual};
    size_t i = countof(kGroupings) - 1;
    if (grouping != JS_UNDEF) {
      const JSVal text = toStrVal(rt, grouping);
      for (i = 0; i < countof(kGroupings) && strView(asPtr<JSString>(text)) != kGroupings[i];)
        i++;
      if (i == countof(kGroupings))
        rt->throwRangeError("Value " + std::string(strView(asPtr<JSString>(text))) + " out of range for Intl.NumberFormat options property useGrouping");
    }
    o.grouping = values[i];
  }
  o.sign = (intl::Sign)intlNamed(rt, options, of, "signDisplay", intl::kSignNames, 0);
  rt->gcTop = gf.prev;
  return intlKnownFormat(choice, o);
}

static JSVal intlNumberText(JSRuntime* rt, const intl::NumberFormat& nf, intl::Decimal number) {
  intl::Parts out(false);
  nf.format(std::move(number), out);
  return fromPtr(TAG_STR, rt->newString(out.text));
}
static JSIntlNumFmt* intlThisNumber(JSRuntime* rt, JSVal th, const char* name) {
  auto* const nf = asNativeVal<JSIntlNumFmt, NK_INTL_NUM>(th);
  if (!nf)
    rt->throwTypeError("Method Intl.NumberFormat.prototype." + std::string(name) + " called on incompatible receiver");
  return nf;
}
static JSVal natIntlNumFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* nf = intlThisNumber(rt, th, "formatToParts");
  intl::Parts out(true);
  nf->format.format(intlDecimal(rt, n > 0 ? a[0] : JS_UNDEF), out);
  return intlPartsArray(rt, out, false);
}
static intl::Parts intlNumberRange(JSRuntime* rt, const JSIntlNumFmt& nf, const JSVal* a, u32 n, bool parts) {
  if (n < 2 || a[0] == JS_UNDEF || a[1] == JS_UNDEF)
    rt->throwTypeError("start or end is undefined");
  OnFrame<intl::Decimal> from(rt, intlDecimal(rt, a[0])), to(rt, intlDecimal(rt, a[1]));
  if (from.kind == intl::Decimal::Kind::Nan || to.kind == intl::Decimal::Kind::Nan)
    rt->throwRangeError("Invalid argument");
  intl::Parts out(parts);
  nf.format.format_range(std::move(from), std::move(to), out);
  return out;
}
static JSVal natIntlNumFormatRange(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlNumberRange(rt, *intlThisNumber(rt, th, "formatRange"), a, n, false).text));
}
static JSVal natIntlNumFormatRangeToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlNumberRange(rt, *intlThisNumber(rt, th, "formatRangeToParts"), a, n, true), true);
}
static JSVal natIntlNumFmtCall(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const auto* nf = intlThisNumber(rt, rt->curNativeCl->upvals[0]->val, "format");
  return intlNumberText(rt, nf->format, intlDecimal(rt, n > 0 ? a[0] : JS_UNDEF));
}
static JSVal natIntlNumGetFormat(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  intlThisNumber(rt, th, "format");
  JSClosure* fn = rt->newClosure(nullptr, natIntlNumFmtCall, 1);
  fn->upvals[0] = rt->newUpval(th);
  return fromPtr(TAG_FUNC, fn);
}
[[gnu::noinline, gnu::cold]] static JSVal natIntlNumResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* nf = intlThisNumber(rt, th, "resolvedOptions");
  const intl::NumberOptions& f = nf->format;
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", nf->locale);
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[f.system].name);
  intlSetText(rt, o, "style", intl::kStyleNames[(size_t)f.style]);
  if (f.style == intl::Style::Currency) {
    intlSetText(rt, o, "currency", f.currency);
    intlSetText(rt, o, "currencyDisplay", intl::kCurrencyDisplayNames[(size_t)f.currency_display]);
    intlSetText(rt, o, "currencySign", f.accounting ? "accounting" : "standard");
  } else if (f.style == intl::Style::Unit) {
    intlSetText(rt, o, "unit", nf->unit);
    intlSetText(rt, o, "unitDisplay", intl::kWidthNames[(size_t)f.unit_width]);
  }
  intlSetDigits(rt, o, f);
  if (f.grouping == intl::Grouping::Never)
    rt->setObjProp(o, rt->internProp("useGrouping"), JS_FALSE);
  else
    intlSetText(rt, o, "useGrouping", intl::kGroupingNames[(size_t)f.grouping]);
  intlSetText(rt, o, "notation", intl::kNotationNames[(size_t)f.notation]);
  if (f.notation == intl::Notation::Compact)
    intlSetText(rt, o, "compactDisplay", intl::kWidthNames[(size_t)f.compact_width]);
  intlSetText(rt, o, "signDisplay", intl::kSignNames[(size_t)f.sign]);
  intlSetRounding(rt, o, f);
  return fromPtr(TAG_OBJ, o);
}
[[gnu::noinline, gnu::cold]] static JSVal natIntlNumFmtCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  OnFrame<std::string> unit(rt);
  const intl::NumberFormat& format = intlNumberFormat(rt, choice, n > 1 ? a[1] : JS_UNDEF, unit);
  JSIntlNumFmt nf{std::move(choice.tag), std::move(unit), format};
  JSObject* o = rt->newObject(0, rt->intlNumProto);
  attachNative<JSIntlNumFmt, NK_INTL_NUM>(o, std::move(nf));
  return fromPtr(TAG_OBJ, o);
}
static JSVal intlToLocaleString(JSRuntime* rt, intl::Decimal number, const JSVal* a, u32 n) {
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  OnFrame<std::string> unit(rt);
  return intlNumberText(rt, intlNumberFormat(rt, choice, n > 1 ? a[1] : JS_UNDEF, unit), std::move(number));
}
static JSVal natNumToLocaleString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlToLocaleString(rt, intl::Decimal(thisNumberValue(rt, th)), a, n);
}

// --- Intl.PluralRules ---
static JSIntlPluralRules* intlThisPlural(JSRuntime* rt, JSVal th, const char* name) {
  auto* const pr = asNativeVal<JSIntlPluralRules, NK_INTL_PLUR>(th);
  if (!pr)
    rt->throwTypeError("Method Intl.PluralRules.prototype." + std::string(name) + " called on incompatible receiver");
  return pr;
}
static JSVal natIntlPluralSelect(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* pr = intlThisPlural(rt, th, "select");
  return fromPtr(TAG_STR, rt->newString(intl::kPluralNames[(size_t)pr->format.plural_of(intlDecimal(rt, n > 0 ? a[0] : JS_UNDEF), pr->rules)]));
}
static JSVal natIntlPluralSelectRange(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* pr = intlThisPlural(rt, th, "selectRange");
  if (n < 2 || a[0] == JS_UNDEF || a[1] == JS_UNDEF)
    rt->throwTypeError("startRange or endRange cannot be undefined");
  OnFrame<intl::Decimal> from(rt, intlDecimal(rt, a[0])), to(rt, intlDecimal(rt, a[1]));
  if (from.kind == intl::Decimal::Kind::Nan || to.kind == intl::Decimal::Kind::Nan)
    rt->throwRangeError("Invalid range");
  const auto of = [&](const intl::Decimal& v) { return pr->format.plural_of(v, pr->rules); };
  return fromPtr(TAG_STR, rt->newString(intl::kPluralNames[(size_t)intl::plural_range(pr->name, of(from), of(to))]));
}
static JSVal natIntlPluralResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* pr = intlThisPlural(rt, th, "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal root = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  intlSetText(rt, o, "locale", pr->locale);
  intlSetText(rt, o, "type", pr->ordinal ? "ordinal" : "cardinal");
  const intl::NumberOptions& f = pr->format.options();
  intlSetText(rt, o, "notation", intl::kNotationNames[(size_t)f.notation]);
  if (f.notation == intl::Notation::Compact)
    intlSetText(rt, o, "compactDisplay", intl::kWidthNames[(size_t)f.compact_width]);
  intlSetDigits(rt, o, pr->format);
  JSArray* const names = rt->newArray(0);
  rt->setObjProp(o, rt->internProp("pluralCategories"), fromPtr(TAG_ARR, names));
  for (std::string_view rules = pr->rules; !rules.empty();) {
    rt->arrAppend(names, fromPtr(TAG_STR, rt->newString(rules.substr(0, rules.find(':')))));
    const size_t end = rules.find(';');
    rules = end == rules.npos ? std::string_view() : rules.substr(end + 1);
  }
  rt->arrAppend(names, fromPtr(TAG_STR, rt->newString("other")));
  intlSetRounding(rt, o, pr->format);
  rt->gcTop = gf.prev;
  return root;
}
[[gnu::noinline, gnu::cold]] static JSVal natIntlPluralCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char *of = "PluralRules", *kTypes[] = {"cardinal", "ordinal"}, *kMatchers[] = {"lookup", "best fit"}, *kDisplays[] = {"short", "long"};
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  JSVal options = intlOptions(rt, n > 1 ? a[1] : JS_UNDEF);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  intlNamed(rt, options, of, "localeMatcher", kMatchers, 1);
  OnFrame<JSIntlPluralRules> pr(rt);
  pr.ordinal = intlNamed(rt, options, of, "type", kTypes, 0) != 0;
  OnFrame<intl::NumberOptions> o(rt);
  o.notation = (intl::Notation)intlNamed(rt, options, of, "notation", intl::kNotationNames, 0);
  const size_t display = intlNamed(rt, options, of, "compactDisplay", kDisplays, 0);
  o.compact_width = display ? intl::Width::Long : intl::Width::Short;
  intlReadDigits(rt, options, of, o, 0, 3, o.notation == intl::Notation::Compact);
  pr.format = intl::NumberFormat(choice.name, choice.locale, o);
  pr.rules = pr.ordinal ? intl::ordinal_rules(choice.name) : intl::cardinal_rules(choice.name);
  pr.locale = std::move(choice.tag);
  pr.name = std::move(choice.name);
  rt->gcTop = gf.prev;
  JSObject* made = rt->newObject(0, rt->intlPlurProto);
  attachNative<JSIntlPluralRules, NK_INTL_PLUR>(made, std::move(pr));
  return fromPtr(TAG_OBJ, made);
}

// ECMA-402 9.2.7, FilterLocales: those that there is data for, or for what they end in
[[gnu::cold]] static JSVal natIntlSupportedLocalesOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char* kMatchers[] = {"lookup", "best fit"};
  OnFrame<std::vector<std::string>> list(rt, canonicalizeLocaleList(rt, n > 0 ? a[0] : JS_UNDEF));
  intlNamed(rt, intlOptions(rt, n > 1 ? a[1] : JS_UNDEF), "supportedLocalesOf", "localeMatcher", kMatchers, 1);
  list.erase(std::remove_if(list.begin(), list.end(), [](const std::string& tag) {
               JSIntlLocale parsed;
               std::string_view name;
               if (parseBcp47Locale(tag, parsed))
                 name = parsed.baseName, intl::best_available(name);
               return name.empty();
             }),
             list.end());
  return intlTextArray(rt, list);
}
