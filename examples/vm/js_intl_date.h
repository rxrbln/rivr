// rivr - Intl.DateTimeFormat and toLocaleString() of dates, over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
#pragma once

struct JSIntlDateFmt {
  std::string locale, timeZone;            // as resolvedOptions() gives them
  std::shared_ptr<const VmTimeZone> zone;  // null for the one of the system
  intl::DateFormat format;
  intl::ZoneNames names;  // only if the format shows the zone
};

static intl::DateWidth intlDateWidth(JSRuntime* rt, JSVal options, const char* name, std::initializer_list<intl::DateWidth> allowed) {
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

static const intl::DateFormat& intlKnownDateFormat(const IntlChoice& choice, const intl::DateOptions& options) {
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
static void intlKeepKey(IntlChoice& choice, std::string_view key, const std::string& value) {
  const std::string text = std::string(key) + (value.empty() ? "" : "-") + value;
  const size_t at = choice.tag.find("-u-");
  if (at == std::string::npos)
    choice.tag += "-u-" + text;
  else
    choice.tag.insert(at + 3, text + "-");
}
// The calendar of a name; the two that need sightings of the moon are the one of Umm al-Qura
static bool intlCalendar(std::string_view name, intl::Calendar& out) {
  const std::string lower = intlToLower(name);
  name = intl::canonical_value("ca", lower);
  return intl::find_calendar(name == "islamic" || name == "islamic-rgsa" ? "islamic-umalqura" : name, out);
}

enum class IntlDateKind : uint8_t { Any,
                                    Date,
                                    Time };  // what must be there, and with it what is taken if it is not
// ECMA-402 11.1.2, CreateDateTimeFormat; `all` for toLocaleString(), which shows date and time
[[gnu::cold]] static JSIntlDateFmt intlDateFormat(JSRuntime* rt, JSVal locales, JSVal given, IntlDateKind required, bool all) {
  static constexpr const char of[] = "DateTimeFormat";
  using W = intl::DateWidth;
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, locales));
  JSVal options = intlOptions(rt, given);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  static constexpr const char *kMatchers[] = {"lookup", "best fit"}, *kFormats[] = {"basic", "best fit"}, *kCycles[] = {"", "h11", "h12", "h23", "h24"};
  static constexpr char kLetters[] = {0, 'K', 'h', 'H', 'k'};
  intlNamed(rt, options, of, "localeMatcher", kMatchers, 1);
  intl::DateOptions o;
  bool calendar = false;
  if (const JSVal v = get("calendar"); v != JS_UNDEF) {
    const std::string_view name = strView(asPtr<JSString>(toStrVal(rt, v)));
    if (!intlIsUValStr(name))
      rt->throwRangeError("Invalid calendar : " + std::string(name));
    calendar = intlCalendar(name, o.calendar);
  }
  o.system = intlSystem(rt, options, choice);
  const JSVal hour12 = get("hour12");
  o.hour_letter = kLetters[intlNamed(rt, options, of, "hourCycle", kCycles, 0)];
  const char usual = intl::default_hour(choice.name);
  if (hour12 != JS_UNDEF) {
    const bool short12 = usual == 'h' || usual == 'K', japan = choice.name.size() > 3 && choice.name.compare(choice.name.size() - 3, 3, "-JP") == 0;
    o.hour_letter = !isTruthy(hour12) ? (short12 ? 'H' : usual) : short12 ? usual
                                                              : japan     ? 'K'
                                                                          : 'h';
  } else if (const std::string* const key = choice.key("hc")) {
    for (size_t i = 1; i < countof(kCycles); i++)
      if (*key == kCycles[i] && (!o.hour_letter || o.hour_letter == kLetters[i])) {
        o.hour_letter = kLetters[i];
        intlKeepKey(choice, "hc", *key);
      }
  }
  const std::string* const key = choice.key("ca");
  if (intl::Calendar own; key && intlCalendar(*key, own) && (!calendar || own == o.calendar)) {
    o.calendar = own;
    intlKeepKey(choice, "ca", std::string(intl::calendar_name(own)));
  } else if (!calendar) {
    o.calendar = intl::default_calendar(choice.name);
  }
  if (!o.hour_letter)
    o.hour_letter = usual;
  OnFrame<JSIntlDateFmt> out(rt);
  if (const JSVal v = get("timeZone"); v != JS_UNDEF) {
    const OnFrame<std::string> name(rt, strView(asPtr<JSString>(toStrVal(rt, v))));
    out.zone = VmTimeZone::find(name);
    if (!out.zone)
      rt->throwRangeError("Invalid time zone specified: " + name);
    out.timeZone = out.zone->name;
  } else {
    out.timeZone = VmTimeZone::systemName(localZoneOffset(nowUtcMs()).seconds);
  }
  const char* field = nullptr;  // the first one that is given
  const auto width = [&](const char* name, std::initializer_list<W> allowed) {
    const W w = intlDateWidth(rt, options, name, allowed);
    if (w != W::None && !field)
      field = name;
    return w;
  };
  o.weekday = width("weekday", {W::Narrow, W::Short, W::Long});
  o.era = width("era", {W::Narrow, W::Short, W::Long});
  o.year = width("year", {W::TwoDigit, W::Numeric});
  o.month = width("month", {W::TwoDigit, W::Numeric, W::Narrow, W::Short, W::Long});
  o.day = width("day", {W::TwoDigit, W::Numeric});
  o.day_period = width("dayPeriod", {W::Narrow, W::Short, W::Long});
  o.hour = width("hour", {W::TwoDigit, W::Numeric});
  o.minute = width("minute", {W::TwoDigit, W::Numeric});
  o.second = width("second", {W::TwoDigit, W::Numeric});
  o.fraction = intlNumberOption(rt, get("fractionalSecondDigits"), "fractionalSecondDigits", 1, 3, 0);
  if (o.fraction && !field)
    field = "fractionalSecondDigits";
  o.zone = (intl::ZoneWidth)intlNamed(rt, options, of, "timeZoneName", intl::kZoneWidthNames, 0);
  if (o.zone != intl::ZoneWidth::None && !field)
    field = "timeZoneName";
  intlNamed(rt, options, of, "formatMatcher", kFormats, 1);
  o.date_style = (intl::DateStyle)intlNamed(rt, options, of, "dateStyle", intl::kDateStyleNames, (size_t)intl::DateStyle::None);
  o.time_style = (intl::DateStyle)intlNamed(rt, options, of, "timeStyle", intl::kDateStyleNames, (size_t)intl::DateStyle::None);
  rt->gcTop = gf.prev;
  const bool dateStyle = o.date_style != intl::DateStyle::None, timeStyle = o.time_style != intl::DateStyle::None;
  if (dateStyle || timeStyle) {
    if (field)
      rt->throwTypeError(std::string("Can't set option ") + field + " when " + (dateStyle ? "dateStyle" : "timeStyle") + " is used");
    if (dateStyle ? required == IntlDateKind::Time : required == IntlDateKind::Date)
      rt->throwTypeError(std::string("Invalid option : ") + (dateStyle ? "dateStyle" : "timeStyle"));
    if (timeStyle && required == IntlDateKind::Date)
      rt->throwTypeError("Invalid option : timeStyle");
  } else if (!(required != IntlDateKind::Time && o.has_date()) && !(required != IntlDateKind::Date && o.has_time())) {
    if (required != IntlDateKind::Time)
      o.year = o.month = o.day = W::Numeric;
    if (required == IntlDateKind::Time || all)
      o.hour = o.minute = o.second = W::Numeric;
  }
  out.format = intlKnownDateFormat(choice, o);
  if (o.zone != intl::ZoneWidth::None || o.time_style <= intl::DateStyle::Long)
    out.names = intl::ZoneNames(choice.name, choice.locale, o.system, out.timeZone);
  out.locale = std::move(choice.tag);
  return out;
}

static intl::DateFormat::ZoneText intlMoment(const JSIntlDateFmt& f, double ms, intl::Moment& m) {
  const VmTimeZone::Offset off = f.zone ? f.zone->at((int64_t)std::floor(ms / 1000.0)) : localZoneOffset(ms);
  const DateParts p = utcPartsFromMs(ms + off.seconds * 1000.0);
  m.year = p.year;
  m.month = p.month;
  m.day = p.day;
  m.weekday = p.wday;
  m.hour = p.hour;
  m.minute = p.min;
  m.second = p.sec;
  m.millisecond = p.ms;
  return [&f, ms](char letter, size_t size) { return f.names.text((int64_t)std::floor(ms / 1000.0), letter, size, intlZoneClock(f.zone.get(), f.timeZone)); };
}
static void intlWriteDate(const JSIntlDateFmt& f, double ms, intl::Parts& out) {
  intl::Moment m;
  const auto zone = intlMoment(f, ms, m);
  f.format.format(m, zone, out);
}
// Browsers give a plain space for the narrow one that CLDR has before AM and PM, but not in formatToParts()
static std::string intlPlainSpaces(intl::Parts out) {
  static constexpr std::string_view kNarrow = "\u202f";
  for (size_t at = 0; (at = out.text.find(kNarrow, at)) != std::string::npos; at++)
    out.text.replace(at, kNarrow.size(), 1, ' ');
  return std::move(out.text);
}
static std::string intlDateText(const JSIntlDateFmt& f, double ms) {
  intl::Parts out(false);
  intlWriteDate(f, ms, out);
  return intlPlainSpaces(std::move(out));
}
static double intlDateArg(JSRuntime* rt, const JSVal* a, u32 n) {
  if (n == 0 || a[0] == JS_UNDEF)
    return nowUtcMs();
  auto* d = asNativeVal<JSDate, NK_DATE>(a[0]);
  const double ms = d ? d->ms : rt->toNumberVal(a[0]);
  if (!std::isfinite(ms) || std::fabs(ms) > 8.64e15)
    rt->throwRangeError("Invalid time value");
  return std::trunc(ms);
}
static JSIntlDateFmt* intlThisDate(JSRuntime* rt, JSVal th, const char* name) {
  auto* const f = asNativeVal<JSIntlDateFmt, NK_INTL_DT>(th);
  if (!f)
    rt->throwTypeError("Method Intl.DateTimeFormat.prototype." + std::string(name) + " called on incompatible receiver");
  return f;
}
static JSVal natIntlDtFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* f = intlThisDate(rt, th, "formatToParts");
  const double ms = intlDateArg(rt, a, n);
  intl::Parts out(true);
  intlWriteDate(*f, ms, out);
  return intlPartsArray(rt, out, false);
}
static intl::Parts intlDateRange(JSRuntime* rt, const JSIntlDateFmt& f, const JSVal* a, u32 n, bool parts) {
  if (n < 2 || a[0] == JS_UNDEF || a[1] == JS_UNDEF)
    rt->throwTypeError("startDate or endDate cannot be undefined");
  const double from = intlDateArg(rt, a, 1), to = intlDateArg(rt, a + 1, 1);
  intl::Moment first, second;
  const auto zone = intlMoment(f, from, first), otherZone = intlMoment(f, to, second);
  intl::Parts out(parts);
  f.format.format_range(first, zone, second, otherZone, out);
  return out;
}
static JSVal natIntlDtFormatRange(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlPlainSpaces(intlDateRange(rt, *intlThisDate(rt, th, "formatRange"), a, n, false))));
}
static JSVal natIntlDtFormatRangeToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlDateRange(rt, *intlThisDate(rt, th, "formatRangeToParts"), a, n, true), true);
}
static JSVal natIntlDtFmtCall(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const auto* f = intlThisDate(rt, rt->curNativeCl->upvals[0]->val, "format");
  return fromPtr(TAG_STR, rt->newString(intlDateText(*f, intlDateArg(rt, a, n))));
}
static JSVal natIntlDtGetFormat(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  intlThisDate(rt, th, "format");
  JSClosure* fn = rt->newClosure(nullptr, natIntlDtFmtCall, 1);
  fn->upvals[0] = rt->newUpval(th);
  return fromPtr(TAG_FUNC, fn);
}
[[gnu::noinline, gnu::cold]] static JSVal natIntlDtResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* f = intlThisDate(rt, th, "resolvedOptions");
  JSObject* const o = rt->newObject(0, rt->objProto);
  JSVal root = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  const intl::DateOptions& options = f->format.options();
  const bool styles = options.date_style != intl::DateStyle::None || options.time_style != intl::DateStyle::None;
  const intl::DateFields has = f->format.fields();
  const auto put = [&](const char* name, intl::DateWidth w) {
    if (!styles && w != intl::DateWidth::None)
      intlSetText(rt, o, name, intl::kDateWidthNames[(size_t)w]);
  };
  intlSetText(rt, o, "locale", f->locale);
  intlSetText(rt, o, "calendar", intl::calendar_name(options.calendar));
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[options.system].name);
  intlSetText(rt, o, "timeZone", f->timeZone);
  if (has.hour != intl::DateWidth::None) {
    const char letter = f->format.hour_letter();
    intlSetText(rt, o, "hourCycle", letter == 'K' ? "h11" : letter == 'h' ? "h12"
                                                        : letter == 'H'   ? "h23"
                                                                          : "h24");
    rt->setObjProp(o, rt->internProp("hour12"), letter == 'K' || letter == 'h' ? JS_TRUE : JS_FALSE);
  }
  put("weekday", has.weekday);
  put("era", has.era);
  put("year", has.year);
  put("month", has.month);
  put("day", has.day);
  put("dayPeriod", has.day_period);
  put("hour", has.hour);
  put("minute", has.minute);
  put("second", has.second);
  if (!styles && has.fraction)
    rt->setObjProp(o, rt->internProp("fractionalSecondDigits"), fromNum(has.fraction));
  if (!styles && has.zone != intl::ZoneWidth::None)
    intlSetText(rt, o, "timeZoneName", intl::kZoneWidthNames[(size_t)has.zone]);
  if (options.date_style != intl::DateStyle::None)
    intlSetText(rt, o, "dateStyle", intl::kDateStyleNames[(size_t)options.date_style]);
  if (options.time_style != intl::DateStyle::None)
    intlSetText(rt, o, "timeStyle", intl::kDateStyleNames[(size_t)options.time_style]);
  rt->gcTop = gf.prev;
  return root;
}
[[gnu::noinline, gnu::cold]] static JSVal natIntlDtFmtCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSIntlDateFmt f = intlDateFormat(rt, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, IntlDateKind::Any, false);
  JSObject* o = rt->newObject(0, rt->intlDtProto);
  attachNative<JSIntlDateFmt, NK_INTL_DT>(o, std::move(f));
  return fromPtr(TAG_OBJ, o);
}

template <int Mode>  // toLocaleString(), toLocaleDateString(), toLocaleTimeString()
static JSVal natDateToLocale(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const double ms = requireDate(rt, th)->ms;
  if (!std::isfinite(ms))
    return fromPtr(TAG_STR, rt->newString("Invalid Date"));
  return fromPtr(TAG_STR, rt->newString(intlDateText(intlDateFormat(rt, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, (IntlDateKind)Mode, Mode == 0), ms)));
}
