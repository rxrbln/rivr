// rivr - Intl.DateTimeFormat and toLocaleString() of dates, over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

struct JSIntlDateFmt {
  std::string locale, timeZone;            // as resolvedOptions() gives them
  std::shared_ptr<const VmTimeZone> zone;  // null for the one of the system
  intl::DateFormat format;
  intl::ZoneNames names;  // only if the format shows the zone
  // For the objects of Temporal: what the caller gave, and the formats made from it when they were needed
  std::string name;
  intl::Locale data = intl::kRoot;
  intl::DateOptions given;
  bool zoned = false;  // for Temporal.ZonedDateTime.prototype.toLocaleString()
  mutable std::vector<std::pair<TemporalKind, intl::DateFormat>> temporal;
  JSVal bound = JS_UNDEF;  // what the getter `format` gave
};

inline intl::DateWidth intlDateWidth(JSRuntime* rt, JSVal options, const char* name, std::initializer_list<intl::DateWidth> allowed) {
  const JSVal v = options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name));
  if (v == JS_UNDEF)
    return intl::DateWidth::None;
  const JSVal text = toStrVal(rt, v);
  const std::string_view given = strView(asPtr<JSString>(text));
  for (const intl::DateWidth w : allowed)
    if (given == intl::kDateWidthNames[(size_t)w])
      return w;
  rt->throwRangeError("Value " + std::string(given) + " out of range for Intl.DateTimeFormat options property " + name);
}

inline const intl::DateFormat& intlKnownDateFormat(const IntlChoice& choice, const intl::DateOptions& options) {
  thread_local std::vector<intl::DateFormat> known;
  static constexpr size_t kKept = 8;
  for (size_t i = 0; i < known.size(); i++)
    if (known[i].name() == choice.name && known[i].options() == options)
      return known[i];
  if (known.size() == kKept)
    known.erase(known.begin());
  return known.emplace_back(choice.name, choice.locale, options);
}

// Puts a key before the others of the extension -u-, which are in the order of the alphabet
inline void intlKeepKey(IntlChoice& choice, std::string_view key, const std::string& value) {
  const std::string text = std::string(key) + (value.empty() ? "" : "-") + value;
  const size_t at = choice.tag.find("-u-");
  if (at == std::string::npos)
    choice.tag += "-u-" + text;
  else
    choice.tag.insert(at + 3, text + "-");
}
// The calendar of a name; `islamic` stands for the one with the tabular rules (the proposal of eras and codes of months)
inline bool intlCalendar(std::string_view name, intl::Calendar& out) {
  const std::string lower = intlToLower(name);
  name = intl::canonical_value("ca", lower);
  return intl::find_calendar(name == "islamic" ? "islamic-tbla" : name, out);
}

enum class IntlDateKind : uint8_t { Any,
                                    Date,
                                    Time };  // what must be there, and with it what is taken if it is not
[[gnu::cold]] JSIntlDateFmt intlDateFormat(JSRuntime* rt, JSVal locales, JSVal given, IntlDateKind required, bool all, const temporal::Zone* zone = nullptr);

// What is formatted: a time value, or an object of Temporal
struct IntlDateValue {
  double ms = 0;
  const JSTemporal* temporal = nullptr;
  const intl::DateFormat* format = nullptr;
  bool plain = false;  // ms is what the clock shows

  IntlDateValue() = default;
  IntlDateValue(const JSIntlDateFmt& f, double t) : ms(t), format(&f.format) {}
};
IntlDateValue intlDateValue(JSRuntime* rt, const JSVal* a, u32 n);
// HandleDateTimeValue
void intlHandleDate(JSRuntime* rt, const JSIntlDateFmt& f, IntlDateValue& v);

intl::DateFormat::ZoneText intlMoment(const JSIntlDateFmt& f, const IntlDateValue& v, intl::Moment& m);
// Browsers give a plain space for the narrow one that CLDR has before AM and PM
inline void intlPlainSpaces(intl::Parts& out) {
  static constexpr std::string_view kNarrow = "\u202f";
  for (size_t at = 0; (at = out.text.find(kNarrow, at)) != std::string::npos; at++) {
    out.text.replace(at, kNarrow.size(), 1, ' ');
    for (auto& e : out.list)
      if (e.end > at)
        e.end -= kNarrow.size() - 1;
  }
}
inline void intlWriteDate(const JSIntlDateFmt& f, const IntlDateValue& v, intl::Parts& out) {
  intl::Moment m;
  const auto zone = intlMoment(f, v, m);
  v.format->format(m, zone, out);
  intlPlainSpaces(out);
}
inline std::string intlDateText(const JSIntlDateFmt& f, const IntlDateValue& v) {
  intl::Parts out(false);
  intlWriteDate(f, v, out);
  return std::move(out.text);
}
inline JSIntlDateFmt* intlThisDate(JSRuntime* rt, JSVal th, const char* name) {
  auto* const f = asNativeVal<JSIntlDateFmt, NK_INTL_DT>(th);
  if (!f)
    rt->throwTypeError("Method Intl.DateTimeFormat.prototype." + std::string(name) + " called on incompatible receiver");
  return f;
}
inline JSVal natIntlDtFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* f = intlThisDate(rt, th, "formatToParts");
  IntlDateValue v = intlDateValue(rt, a, n);
  intlHandleDate(rt, *f, v);
  intl::Parts out(true);
  intlWriteDate(*f, v, out);
  return intlPartsArray(rt, out, false);
}
inline intl::Parts intlDateRange(JSRuntime* rt, const JSIntlDateFmt& f, const JSVal* a, u32 n, bool parts) {
  if (n < 2 || a[0] == JS_UNDEF || a[1] == JS_UNDEF)
    rt->throwTypeError("startDate or endDate cannot be undefined");
  IntlDateValue from = intlDateValue(rt, a, 1), to = intlDateValue(rt, a + 1, 1);
  if (!from.temporal != !to.temporal || (from.temporal && from.temporal->kind != to.temporal->kind))
    rt->throwTypeError("startDate and endDate must be of the same kind");
  intlHandleDate(rt, f, from);
  intlHandleDate(rt, f, to);
  intl::Moment first, second;
  const auto zone = intlMoment(f, from, first), otherZone = intlMoment(f, to, second);
  intl::Parts out(parts);
  from.format->format_range(first, zone, second, otherZone, out);
  intlPlainSpaces(out);
  return out;
}
inline JSVal natIntlDtFormatRange(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlDateRange(rt, *intlThisDate(rt, th, "formatRange"), a, n, false).text));
}
inline JSVal natIntlDtFormatRangeToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlDateRange(rt, *intlThisDate(rt, th, "formatRangeToParts"), a, n, true), true);
}
inline JSVal natIntlDtFmtCall(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const auto* f = intlThisDate(rt, rt->curNativeCl->upvals[0]->val, "format");
  IntlDateValue v = intlDateValue(rt, a, n);
  intlHandleDate(rt, *f, v);
  return fromPtr(TAG_STR, rt->newString(intlDateText(*f, v)));
}
inline JSVal natIntlDtGetFormat(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  th = intlUnwrap<JSIntlDateFmt, NK_INTL_DT>(rt, th, rt->intlDtProto);
  return intlBound(rt, th, intlThisDate(rt, th, "format")->bound, natIntlDtFmtCall, 1);
}
[[gnu::noinline, gnu::cold]] JSVal natIntlDtResolved(JSRuntime* rt, JSVal th, const JSVal*, u32);
[[gnu::noinline, gnu::cold]] JSVal natIntlDtFmtCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

template <int Mode>  // toLocaleString(), toLocaleDateString(), toLocaleTimeString()
JSVal natDateToLocale(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const double ms = requireDate(rt, th)->ms;
  if (!std::isfinite(ms))
    return fromPtr(TAG_STR, rt->newString("Invalid Date"));
  const JSIntlDateFmt f = intlDateFormat(rt, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, (IntlDateKind)Mode, Mode == 0);
  return fromPtr(TAG_STR, rt->newString(intlDateText(f, {f, ms})));
}
