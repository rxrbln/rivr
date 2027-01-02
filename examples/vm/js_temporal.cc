// rivr - JavaScript Temporal (tc39.es/proposal-temporal)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

namespace {

using namespace temporal;
using Kind = TemporalKind;

constexpr const char* kKindNames[] = {"Instant", "ZonedDateTime", "PlainDate", "PlainTime", "PlainDateTime", "PlainYearMonth", "PlainMonthDay", "Duration"};

[[noreturn, gnu::noinline, gnu::cold]] void badRange(JSRuntime* rt, const char* what) { rt->throwRangeError(std::string("Invalid ") + what); }
[[noreturn, gnu::noinline, gnu::cold]] void badType(JSRuntime* rt, const char* what) { rt->throwTypeError(what); }
void need(JSRuntime* rt, bool ok, const char* what) {
  if (!ok)
    badRange(rt, what);
}

// --- Objects ---

JSVal give(JSRuntime* rt, const JSTemporal& t) {
  JSObject* const o = rt->newObject(0, rt->temporalProtos[(size_t)t.kind]);
  attachNative<JSTemporal, NK_TEMPORAL>(o, t);
  return fromPtr(TAG_OBJ, o);
}
JSVal giveText(JSRuntime* rt, const std::string& s) { return fromPtr(TAG_STR, rt->newString(s)); }

JSTemporal instant(Int ns) {
  JSTemporal t;
  t.ns = ns;
  return t;
}
JSTemporal zoned(Int ns, const Zone& zone, Calendar calendar) {
  JSTemporal t;
  t.kind = Kind::ZonedDateTime;
  t.calendar = calendar;
  t.zone = zone;
  t.ns = ns;
  return t;
}
JSTemporal plain(Kind kind, const DateTime& iso, Calendar calendar = Calendar::Iso) {
  JSTemporal t;
  t.kind = kind;
  t.calendar = calendar;
  t.iso = iso;
  return t;
}
JSTemporal plainTime(const Time& time) { return plain(Kind::PlainTime, {{}, time}); }
// With the checks of CreateTemporalDate and its like
JSTemporal checkedPlain(JSRuntime* rt, Kind kind, const DateTime& iso, Calendar calendar) {
  need(rt, kind == Kind::PlainYearMonth ? isMonthInLimits(iso.date) : kind == Kind::PlainDateTime ? inLimits(iso) : inLimits(iso.date), "date");
  return plain(kind, iso, calendar);
}
JSTemporal lasting(JSRuntime* rt, const Duration& d) {
  need(rt, intl::is_valid(d), "duration");
  JSTemporal t;
  t.kind = Kind::Duration;
  t.duration = d;
  return t;
}
JSTemporal lasting(JSRuntime* rt, const Span& s, Unit largest, bool negate = false) {
  Duration d{};
  need(rt, durationOf(s, largest, d), "duration");
  return lasting(rt, negate ? negated(d) : d);
}

const JSTemporal& thisOf(JSRuntime* rt, JSVal th, Kind kind) {
  const JSTemporal* const t = asTemporal(th, kind);
  if (!t)
    rt->throwTypeError(std::string("Receiver is not a Temporal.") + kKindNames[(size_t)kind]);
  return *t;
}
JSVal arg(const JSVal* a, u32 n, u32 i) { return i < n ? a[i] : JS_UNDEF; }
JSVal get(JSRuntime* rt, JSVal o, const char* name) { return o == JS_UNDEF ? JS_UNDEF : rt->getProp(o, rt->internProp(name)); }

Int nsOfBigInt(JSRuntime* rt, JSVal v) {
  const JSVal big = rt->toBigIntValue(v);
  Int out = 0;
  bool negative = false;
  if (isBigIntPtr(big)) {
    const JSBigInt* const b = asBigIntPtr(big);
    need(rt, b->len <= 3, "epoch nanoseconds");
    for (u32 i = b->len; i-- > 0;)
      out = out * 4294967296 + b->limbs[i];
    negative = b->neg;
  }
  const Int ns = negative ? -out : out;
  need(rt, isInstant(ns), "epoch nanoseconds");
  return ns;
}
JSVal bigIntOf(JSRuntime* rt, Int ns) {
  VmBigInt b;
  b.neg = ns < 0;
  for (Int rest = ns < 0 ? -ns : ns; rest; rest = rest / 4294967296)
    b.d.push_back((uint32_t)(uint64_t)rest);
  return rt->newBigInt(b);
}
Int nsOfMs(JSRuntime* rt, double ms) {
  need(rt, std::trunc(ms) == ms && std::fabs(ms) <= 8.64e15, "epoch milliseconds");
  return (Int)ms * 1000000;
}

// --- Numbers and options ---

double toIntegerWithTruncation(JSRuntime* rt, JSVal v) {
  const double d = rt->toNumberVal(v);
  need(rt, std::isfinite(d), "number");
  return std::trunc(d) + 0.0;
}
double toIntegerIfIntegral(JSRuntime* rt, JSVal v) {
  const double d = rt->toNumberVal(v);
  need(rt, std::isfinite(d) && std::trunc(d) == d, "integer");
  return d + 0.0;
}
// Numbers of this size are past all limits already
int64_t clamped(double d) { return (int64_t)std::clamp(d, -9e18, 9e18); }

JSVal optionsOf(JSRuntime* rt, JSVal v) {
  if (v != JS_UNDEF && !isObjectLike(v))
    badType(rt, "Options must be an object");
  return v;
}
// Options that may be the text of one of them
JSVal optionsOr(JSRuntime* rt, JSVal v, const char* name, JSVal& text) {
  if (v == JS_UNDEF)
    badType(rt, "An option is needed");
  text = isTag(v, TAG_STR) ? v : JS_UNDEF;
  (void)name;
  return isTag(v, TAG_STR) ? JS_UNDEF : optionsOf(rt, v);
}
[[noreturn, gnu::cold]] void badOption(JSRuntime* rt, const char* name, JSVal text) {
  rt->throwRangeError("Value " + std::string(strView(asPtr<JSString>(text))) + " out of range for option " + name);
}
template <size_t N>
size_t choice(JSRuntime* rt, JSVal options, const char* name, const char* const (&names)[N], size_t fallback) {
  const JSVal v = get(rt, options, name);
  if (v == JS_UNDEF)
    return fallback;
  const JSVal text = toStrVal(rt, v);
  for (size_t i = 0; i < N; i++)
    if (strView(asPtr<JSString>(text)) == names[i])
      return i;
  badOption(rt, name, text);
}
bool rejects(JSRuntime* rt, JSVal options) {
  static constexpr const char* kNames[] = {"constrain", "reject"};
  return choice(rt, options, "overflow", kNames, 0) == 1;
}
Choice disambiguation(JSRuntime* rt, JSVal options) { return (Choice)choice(rt, options, "disambiguation", kChoiceNames, 0); }
OffsetUse offsetUse(JSRuntime* rt, JSVal options, OffsetUse fallback) { return (OffsetUse)choice(rt, options, "offset", kOffsetUseNames, (size_t)fallback); }
Show showCalendar(JSRuntime* rt, JSVal options) { return (Show)choice(rt, options, "calendarName", kShowNames, 0); }
Rounding roundingMode(JSRuntime* rt, JSVal options, Rounding fallback) { return (Rounding)choice(rt, options, "roundingMode", intl::kRoundingNames, (size_t)fallback); }
int64_t roundingIncrement(JSRuntime* rt, JSVal options) {
  const JSVal v = get(rt, options, "roundingIncrement");
  const double d = v == JS_UNDEF ? 1 : toIntegerWithTruncation(rt, v);
  need(rt, d >= 1 && d <= 1e9, "roundingIncrement");
  return (int64_t)d;
}
int fractionalDigits(JSRuntime* rt, JSVal options) {
  const JSVal v = get(rt, options, "fractionalSecondDigits");
  if (v == JS_UNDEF)
    return kAsNeeded;
  if (!isNum(v)) {
    const JSVal text = toStrVal(rt, v);
    if (strView(asPtr<JSString>(text)) != "auto")
      badOption(rt, "fractionalSecondDigits", text);
    return kAsNeeded;
  }
  const double d = std::floor(asNum(v));
  need(rt, d >= 0 && d <= 9, "fractionalSecondDigits");
  return (int)d;
}
Unit unitNamed(JSRuntime* rt, const char* name, JSVal text) {
  std::string_view given = strView(asPtr<JSString>(text));
  if (given == "auto")
    return Unit::Auto;
  if (given.size() > 1 && given.back() == 's')
    given.remove_suffix(1);
  for (size_t i = 0; i < countof(kUnitNames); i++)
    if (given == kUnitNames[i])
      return (Unit)i;
  badOption(rt, name, text);
}
Unit unitOption(JSRuntime* rt, JSVal options, const char* name) {
  const JSVal v = get(rt, options, name);
  return v == JS_UNDEF ? Unit::Unset : unitNamed(rt, name, toStrVal(rt, v));
}
enum UnitGroup : u8 { kDateUnits = 1, kTimeUnits = 2, kAllUnits = 3, kOrAuto = 4, kOrDay = 8 };
void checkUnit(JSRuntime* rt, Unit u, unsigned group) {
  if (u == Unit::Unset || (u == Unit::Auto && (group & kOrAuto)) || (u == Unit::Day && (group & kOrDay)))
    return;
  need(rt, u != Unit::Auto && (group & (isDateUnit(u) ? kDateUnits : kTimeUnits)), "unit");
}
void checkIncrement(JSRuntime* rt, int64_t step, int64_t whole, bool inclusive) { need(rt, step <= whole - !inclusive && whole % step == 0, "roundingIncrement"); }
void checkStep(JSRuntime* rt, int64_t step, Unit unit) {
  if (const int most = kMostOfUnit[(size_t)unit])
    checkIncrement(rt, step, most, false);
}

struct RoundTo {
  Unit unit;
  int64_t step;
  Rounding mode;
};
// What round() of a point in time or a time of day is told. The caller checks the increment
RoundTo roundToOf(JSRuntime* rt, JSVal v, unsigned units) {
  JSVal text;
  const JSVal options = optionsOr(rt, v, "smallestUnit", text);
  const int64_t step = roundingIncrement(rt, options);
  const Rounding mode = roundingMode(rt, options, Rounding::HalfExpand);
  const Unit unit = text != JS_UNDEF ? unitNamed(rt, "smallestUnit", text) : unitOption(rt, options, "smallestUnit");
  need(rt, unit != Unit::Unset, "smallestUnit");
  checkUnit(rt, unit, units);
  return {unit, step, mode};
}
void checkDayStep(JSRuntime* rt, const RoundTo& to) {
  if (to.unit == Unit::Day)
    checkIncrement(rt, to.step, 1, true);
  else
    checkStep(rt, to.step, to.unit);
}

struct Difference {
  Unit smallest, largest;
  int64_t step;
  Rounding mode;
};
Difference differenceOf(JSRuntime* rt, JSVal options, bool since, UnitGroup group, bool noDays, Unit smallest, Unit usual) {
  optionsOf(rt, options);
  Difference d;
  d.largest = unitOption(rt, options, "largestUnit");
  d.step = roundingIncrement(rt, options);
  d.mode = roundingMode(rt, options, Rounding::Trunc);
  d.smallest = unitOption(rt, options, "smallestUnit");
  const auto allowed = [&](Unit u) { return !noDays || (u != Unit::Week && u != Unit::Day); };
  checkUnit(rt, d.largest, group | kOrAuto);
  need(rt, allowed(d.largest), "largestUnit");
  checkUnit(rt, d.smallest, group);
  if (d.smallest == Unit::Unset)
    d.smallest = smallest;
  need(rt, allowed(d.smallest), "smallestUnit");
  if (d.largest >= Unit::Auto)
    d.largest = larger(usual, d.smallest);
  need(rt, d.largest <= d.smallest, "largestUnit");
  checkStep(rt, d.step, d.smallest);
  if (since)
    d.mode = negated(d.mode);
  return d;
}
// How toString() writes seconds
struct TextOptions {
  Precision precision;
  Rounding mode;
};

// --- Calendars and time zones ---

Calendar calendarNamed(JSRuntime* rt, std::string_view name) {
  Calendar out = Calendar::Iso;
  bool known;
  {
    const std::string lower = intlToLower(name);
    known = intl::find_calendar(intl::canonical_value("ca", lower), out);
  }
  need(rt, known, "calendar");
  return out;
}
// Of the arguments of the constructors
Calendar calendarArgument(JSRuntime* rt, JSVal v) {
  if (v == JS_UNDEF)
    return Calendar::Iso;
  if (!isTag(v, TAG_STR))
    badType(rt, "The calendar must be a string");
  return calendarNamed(rt, strView(asPtr<JSString>(v)));
}
bool hasCalendar(const JSTemporal* t) { return t && t->kind != Kind::Instant && t->kind != Kind::PlainTime && t->kind != Kind::Duration; }
Calendar toCalendar(JSRuntime* rt, JSVal v) {
  if (const JSTemporal* const t = asTemporal(v); hasCalendar(t))
    return t->calendar;
  if (!isTag(v, TAG_STR))
    badType(rt, "The calendar must be a string");
  const std::string_view text = strView(asPtr<JSString>(v));
  Parsed p;
  if (TextReader(text).read(kAnyGoal, p))
    return p.calendar.empty() ? Calendar::Iso : calendarNamed(rt, p.calendar);
  need(rt, TextReader(text).calendarId(), "calendar");
  return calendarNamed(rt, text);
}
Calendar calendarOf(JSRuntime* rt, JSVal item) {
  if (const JSTemporal* const t = asTemporal(item); hasCalendar(t))
    return t->calendar;
  const JSVal v = get(rt, item, "calendar");
  return v == JS_UNDEF ? Calendar::Iso : toCalendar(rt, v);
}
Calendar calendarOf(JSRuntime* rt, const Parsed& p) { return p.calendar.empty() ? Calendar::Iso : calendarNamed(rt, p.calendar); }

Zone zoneOf(JSRuntime* rt, std::string_view id) {
  Parsed p;
  need(rt, TextReader(id).zoneId(p), "time zone");
  if (p.hasOffset)
    return {nullptr, (int)(p.offset / kMinute)};
  const VmTimeZone* const z = zoneNamed(id);
  need(rt, z, "time zone");
  return {z};
}
Zone toZone(JSRuntime* rt, JSVal v) {
  if (const JSTemporal* const t = asTemporal(v, Kind::ZonedDateTime))
    return t->zone;
  if (!isTag(v, TAG_STR))
    badType(rt, "The time zone must be a string");
  const std::string_view text = strView(asPtr<JSString>(v));
  Parsed p;
  if (TextReader(text).zoneId(p))
    return zoneOf(rt, text);
  need(rt, TextReader(text).read(kAnyGoal, p), "time zone");
  if (!p.zone.empty())
    return zoneOf(rt, p.zone);
  if (p.utc)
    return zoneOf(rt, "UTC");
  need(rt, p.hasOffset && !p.offsetHasSeconds, "time zone");
  return {nullptr, (int)(p.offset / kMinute)};
}
Zone systemZoneOf(JSRuntime* rt) { return zoneOf(rt, VmTimeZone::systemName(localZoneOffset(nowUtcMs()).seconds)); }

// --- Fields of objects that describe a date ---

enum Field : unsigned {  // in the order in which they are read
  kFieldDay, kFieldEra, kFieldEraYear, kFieldHour, kFieldMicrosecond, kFieldMillisecond, kFieldMinute, kFieldMonth, kFieldMonthCode, kFieldNanosecond, kFieldOffset, kFieldSecond, kFieldTimeZone, kFieldYear
};
constexpr const char* kFieldNames[] = {"day", "era", "eraYear", "hour", "microsecond", "millisecond", "minute", "month", "monthCode", "nanosecond", "offset", "second", "timeZone", "year"};
constexpr unsigned bit(Field f) { return 1u << f; }
constexpr unsigned kYearMonthFields = bit(kFieldYear) | bit(kFieldMonth) | bit(kFieldMonthCode), kDateFields = kYearMonthFields | bit(kFieldDay);
constexpr unsigned kTimeFields = bit(kFieldHour) | bit(kFieldMinute) | bit(kFieldSecond) | bit(kFieldMillisecond) | bit(kFieldMicrosecond) | bit(kFieldNanosecond);
constexpr Field kTimeOrder[] = {kFieldHour, kFieldMinute, kFieldSecond, kFieldMillisecond, kFieldMicrosecond, kFieldNanosecond};

struct Fields {
  unsigned has = 0;
  double v[14] = {};  // numbers, by Field
  int code = 0;       // of the month
  bool leapCode = false;
  bool era = false;      // known
  int64_t eraStart = 0;  // its year 0, and whether its years count back
  bool eraBack = false;
  int64_t offset = 0;
  Zone zone;

  void set(Field f, double d) {
    v[f] = d;
    has |= bit(f);
  }
  bool hasField(Field f) const { return has & bit(f); }
  void setTime(const Time& t) {
    for (size_t i = 0; i < 6; i++)
      set(kTimeOrder[i], t.v[i]);
  }
};

JSVal primitiveText(JSRuntime* rt, JSVal v, const char* error) {
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "string");
  if (!isTag(v, TAG_STR))
    badType(rt, error);
  return v;
}
void readMonthCode(JSRuntime* rt, JSVal v, Fields& out) {
  const std::string_view s = strView(asPtr<JSString>(primitiveText(rt, v, "The monthCode must be a string")));
  const auto digit = [&](size_t i) { return s[i] >= '0' && s[i] <= '9'; };
  need(rt, (s.size() == 3 || (s.size() == 4 && s[3] == 'L')) && s[0] == 'M' && digit(1) && digit(2) && (s.size() == 4 || s != "M00"), "monthCode");
  out.code = (s[1] - '0') * 10 + s[2] - '0';
  out.leapCode = s.size() == 4;
}
bool readEra(JSRuntime* rt, Calendar calendar, JSVal v, Fields& out) {
  int64_t next = 0;
  const std::string_view era = strView(asPtr<JSString>(v));
  if (!intl::year_of_era(calendar, era, 0, out.eraStart))
    return false;
  intl::year_of_era(calendar, era, 1, next);
  out.eraBack = next < out.eraStart;
  return true;
}
enum Need : u8 { kNeedNothing, kNeedAny, kNeedZone };
// PrepareCalendarFields
Fields readFields(JSRuntime* rt, Calendar calendar, JSVal o, unsigned wanted, Need needed) {
  Fields out;
  if ((wanted & bit(kFieldYear)) && intl::has_eras(calendar))
    wanted |= bit(kFieldEra) | bit(kFieldEraYear);
  for (unsigned i = 0; i < countof(kFieldNames); i++) {
    const Field f = (Field)i;
    if (!(wanted & bit(f)))
      continue;
    const JSVal v = get(rt, o, kFieldNames[i]);
    if (v == JS_UNDEF) {
      if (f == kFieldTimeZone && needed == kNeedZone)
        badType(rt, "The time zone is missing");
      continue;
    }
    out.has |= bit(f);
    switch (f) {
    case kFieldMonthCode: readMonthCode(rt, v, out); break;
    case kFieldTimeZone: out.zone = toZone(rt, v); break;
    case kFieldEra:
      out.era = readEra(rt, calendar, toStrVal(rt, v), out);
      break;
    case kFieldOffset: {
      Parsed p;
      need(rt, TextReader(strView(asPtr<JSString>(primitiveText(rt, v, "The offset must be a string")))).offsetOnly(p), "offset");
      out.offset = p.offset;
      break;
    }
    default:
      out.v[f] = toIntegerWithTruncation(rt, v);
      need(rt, out.v[f] > 0 || (f != kFieldDay && f != kFieldMonth), kFieldNames[f]);
    }
  }
  if (needed == kNeedAny && !out.has)
    badType(rt, "No field is given");
  return out;
}
// CalendarMergeFields
Fields merged(Calendar calendar, const Fields& old, const Fields& with) {
  Fields out = with;
  const unsigned months = bit(kFieldMonth) | bit(kFieldMonthCode), eras = bit(kFieldEra) | bit(kFieldEraYear), years = eras | bit(kFieldYear);
  unsigned ignored = with.has;
  if (with.has & months)
    ignored |= months;
  if (calendar != Calendar::Iso && (with.has & years))
    ignored |= years;
  if (calendar == Calendar::Japanese && (with.has & (months | bit(kFieldDay))))
    ignored |= eras;
  const unsigned kept = old.has & ~ignored;
  out.has |= kept;
  for (unsigned i = 0; i < countof(out.v); i++)
    if (kept & (1u << i))
      out.v[i] = old.v[i];
  if (kept & bit(kFieldMonthCode)) {
    out.code = old.code;
    out.leapCode = old.leapCode;
  }
  if (kept & bit(kFieldOffset))
    out.offset = old.offset;
  return out;
}
// ISODateToFields
Fields fieldsOf(Calendar calendar, const Date& d, unsigned wanted) {
  Fields out;
  out.has = bit(kFieldMonthCode);
  out.code = d.month;
  double year = (double)d.year, day = d.day;
  if (calendar != Calendar::Iso) {
    intl::CalendarYear in;
    const intl::CalendarDay at = intl::calendar_day(calendar, daysOf(d), in);
    out.code = at.number;
    out.leapCode = at.leap;
    year = (double)at.year;
    day = at.day;
  }
  if (wanted & bit(kFieldYear))
    out.set(kFieldYear, year);
  if (wanted & bit(kFieldDay))
    out.set(kFieldDay, day);
  return out;
}
constexpr unsigned kMonthDayFields = bit(kFieldMonthCode) | bit(kFieldDay);

// CalendarResolveFields, and the conversions of its result for dates, months and days of a month
void checkFields(JSRuntime* rt, Calendar calendar, Fields& f, Kind kind) {
  const bool days = kind == Kind::PlainMonthDay;
  if (!f.hasField(kFieldYear) && (!days || (calendar != Calendar::Iso && (!f.hasField(kFieldMonthCode) || f.hasField(kFieldMonth)))) &&
      (!f.hasField(kFieldEra) || !f.hasField(kFieldEraYear)))
    badType(rt, "The year is missing");
  if (f.hasField(kFieldEra) != f.hasField(kFieldEraYear))
    badType(rt, "Only one of era and eraYear is given");
  if (!f.hasField(kFieldDay))
    badType(rt, "The day is missing");
  if (!f.hasField(kFieldMonth) && !f.hasField(kFieldMonthCode))
    badType(rt, "The month is missing");
  if (f.hasField(kFieldEra)) {
    need(rt, f.era, "era");
    const double year = (double)f.eraStart + (f.eraBack ? -f.v[kFieldEraYear] : f.v[kFieldEraYear]);
    need(rt, !f.hasField(kFieldYear) || f.v[kFieldYear] == year, "eraYear");
    f.set(kFieldYear, year);
  }
}
Date calendarDateFrom(JSRuntime* rt, Calendar calendar, Fields& f, bool reject, Kind kind) {
  Date out;
  const bool coded = f.hasField(kFieldMonthCode), has13 = calendar == Calendar::Coptic || calendar == Calendar::Ethiopic || calendar == Calendar::EthiopicAmeteAlem;
  need(rt, !coded || (f.code >= 1 && f.code <= 12 + has13 && (!f.leapCode || intl::has_leap_month(calendar, f.code))), "monthCode");
  int number = f.code;
  bool leap = f.leapCode;
  int64_t day = clamped(f.v[kFieldDay]);
  if (f.hasField(kFieldYear)) {
    const int64_t year = clamped(f.v[kFieldYear]);
    need(rt, std::abs(year) <= kMostYears, "year");
    intl::CalendarYear in = intl::calendar_year(calendar, year);
    int64_t month = clamped(f.v[kFieldMonth]);
    if (coded) {
      const int place = constrainedMonth(calendar, in, number, leap, false);
      need(rt, !f.hasField(kFieldMonth) || month == place, "month");
      need(rt, !reject || intl::find_month(in, number, leap), "monthCode");
      month = place;
    }
    need(rt, dateOfCalendar(calendar, year, month, day, reject, out), "date");
    if (kind != Kind::PlainMonthDay) {
      need(rt, kind == Kind::PlainYearMonth ? isMonthInLimits(out) : inLimits(out), "date");
      return out;
    }
    need(rt, inLimits(dateOf(in.start)) || inLimits(dateOf(in.start + in.days() - 1)), "year");
    const intl::CalendarDay at = intl::calendar_day(calendar, daysOf(out), in);
    number = at.number;
    leap = at.leap;
    day = at.day;
  }
  need(rt, dateOfMonthDay(calendar, number, leap, day, reject, out), "date");
  return out;
}
Date dateFrom(JSRuntime* rt, Calendar calendar, Fields& f, bool reject, Kind kind) {
  if (kind == Kind::PlainYearMonth)
    f.set(kFieldDay, 1);
  checkFields(rt, calendar, f, kind);
  if (calendar != Calendar::Iso)
    return calendarDateFrom(rt, calendar, f, reject, kind);
  if (f.hasField(kFieldMonthCode)) {
    need(rt, !f.leapCode && f.code >= 1 && f.code <= 12 && (!f.hasField(kFieldMonth) || f.v[kFieldMonth] == f.code), "monthCode");
    f.set(kFieldMonth, f.code);
  }
  Date out;
  const int64_t year = f.hasField(kFieldYear) ? clamped(f.v[kFieldYear]) : 1972;
  need(rt, regulate(year, clamped(f.v[kFieldMonth]), clamped(f.v[kFieldDay]), reject, out), "date");
  if (kind == Kind::PlainMonthDay)
    out.year = 1972;
  need(rt, kind == Kind::PlainYearMonth ? isMonthInLimits(out) : inLimits(out), "date");
  return out;
}
Time timeFrom(JSRuntime* rt, const Fields& f, bool reject) {
  Time out;
  for (size_t i = 0; i < 6; i++) {
    const double d = f.v[kTimeOrder[i]], in = std::clamp(d, 0.0, kTimeLimits[i] - 1.0);
    need(rt, !reject || in == d, kFieldNames[kTimeOrder[i]]);
    out.v[i] = (int)in;
  }
  return out;
}

// --- Conversion of arguments ---

Parsed parse(JSRuntime* rt, JSVal v, unsigned goals, Kind kind) {
  if (!isTag(v, TAG_STR))
    rt->throwTypeError(std::string("Cannot convert the value to a Temporal.") + kKindNames[(size_t)kind]);
  Parsed p;
  const std::string_view text = strView(asPtr<JSString>(v));
  if (!TextReader(text).read(goals, p))
    rt->throwRangeError("Cannot parse '" + std::string(text) + "' as a Temporal." + kKindNames[(size_t)kind]);
  return p;
}

Duration toDuration(JSRuntime* rt, JSVal v);
bool durationFields(JSRuntime* rt, JSVal v, Duration& out) {
  static constexpr u8 kOrder[] = {3, 4, 8, 7, 5, 1, 9, 6, 2, 0};  // by their names
  static constexpr const char* kNames[] = {"years", "months", "weeks", "days", "hours", "minutes", "seconds", "milliseconds", "microseconds", "nanoseconds"};
  bool any = false;
  for (const u8 i : kOrder)
    if (const JSVal f = get(rt, v, kNames[i]); f != JS_UNDEF) {
      out[i] = toIntegerIfIntegral(rt, f);
      any = true;
    }
  return any;
}
Duration toDuration(JSRuntime* rt, JSVal v) {
  Duration out{};
  if (const JSTemporal* const t = asTemporal(v, Kind::Duration))
    return t->duration;
  if (!isObjectLike(v)) {
    if (!isTag(v, TAG_STR))
      badType(rt, "Cannot convert the value to a Temporal.Duration");
    const std::string_view text = strView(asPtr<JSString>(v));
    if (!intl::parse_duration(text, out))
      rt->throwRangeError("Cannot parse '" + std::string(text) + "' as a Temporal.Duration");
    return out;
  }
  if (!durationFields(rt, v, out))
    badType(rt, "No field of a duration is given");
  need(rt, intl::is_valid(out), "duration");
  return out;
}
Duration durationArgument(JSRuntime* rt, JSVal v, bool subtract) {
  const Duration d = toDuration(rt, v);
  return subtract ? negated(d) : d;
}

Int toInstant(JSRuntime* rt, JSVal v) {
  if (const JSTemporal* const t = asTemporal(v); t && (t->kind == Kind::Instant || t->kind == Kind::ZonedDateTime))
    return t->ns;
  if (isObjectLike(v))
    v = rt->toPrimitive(v, "string");
  const Parsed p = parse(rt, v, kInstant, Kind::Instant);
  const Int ns = utcOf({p.date, p.time}) - p.offset;
  need(rt, isInstant(ns), "instant");
  return ns;
}

DateTime localOf(const JSTemporal& t) { return t.kind == Kind::ZonedDateTime ? wallTime(t.zone, t.ns) : t.iso; }

Time toTime(JSRuntime* rt, JSVal v, JSVal options = JS_UNDEF) {
  if (const JSTemporal* const t = asTemporal(v); t && (t->kind == Kind::PlainTime || t->kind == Kind::PlainDateTime || t->kind == Kind::ZonedDateTime)) {
    const Time out = localOf(*t).time;
    rejects(rt, optionsOf(rt, options));
    return out;
  }
  if (isObjectLike(v)) {
    const Fields f = readFields(rt, Calendar::Iso, v, kTimeFields, kNeedAny);
    return timeFrom(rt, f, rejects(rt, optionsOf(rt, options)));
  }
  const Parsed p = parse(rt, v, kTime, Kind::PlainTime);
  rejects(rt, optionsOf(rt, options));
  return p.time;
}

JSTemporal toPlainDate(JSRuntime* rt, JSVal v, JSVal options = JS_UNDEF) {
  if (const JSTemporal* const t = asTemporal(v); t && (t->kind == Kind::PlainDate || t->kind == Kind::PlainDateTime || t->kind == Kind::ZonedDateTime)) {
    const JSTemporal out = plain(Kind::PlainDate, {localOf(*t).date, {}}, t->calendar);
    rejects(rt, optionsOf(rt, options));
    return out;
  }
  if (isObjectLike(v)) {
    const Calendar calendar = calendarOf(rt, v);
    Fields f = readFields(rt, calendar, v, kDateFields, kNeedNothing);
    const bool reject = rejects(rt, optionsOf(rt, options));
    return plain(Kind::PlainDate, {dateFrom(rt, calendar, f, reject, Kind::PlainDate), {}}, calendar);
  }
  const Parsed p = parse(rt, v, kDateTime, Kind::PlainDate);
  const Calendar calendar = calendarOf(rt, p);
  rejects(rt, optionsOf(rt, options));
  return checkedPlain(rt, Kind::PlainDate, {p.date, {}}, calendar);
}

JSTemporal toPlainDateTime(JSRuntime* rt, JSVal v, JSVal options = JS_UNDEF) {
  if (const JSTemporal* const t = asTemporal(v); t && (t->kind == Kind::PlainDate || t->kind == Kind::PlainDateTime || t->kind == Kind::ZonedDateTime)) {
    const DateTime local = localOf(*t);
    const Calendar calendar = t->calendar;
    rejects(rt, optionsOf(rt, options));
    return checkedPlain(rt, Kind::PlainDateTime, local, calendar);
  }
  if (isObjectLike(v)) {
    const Calendar calendar = calendarOf(rt, v);
    Fields f = readFields(rt, calendar, v, kDateFields | kTimeFields, kNeedNothing);
    const bool reject = rejects(rt, optionsOf(rt, options));
    const Date date = dateFrom(rt, calendar, f, reject, Kind::PlainDate);
    return checkedPlain(rt, Kind::PlainDateTime, {date, timeFrom(rt, f, reject)}, calendar);
  }
  const Parsed p = parse(rt, v, kDateTime, Kind::PlainDateTime);
  const Calendar calendar = calendarOf(rt, p);
  rejects(rt, optionsOf(rt, options));
  return checkedPlain(rt, Kind::PlainDateTime, {p.date, p.time}, calendar);
}

// What a text or the fields of an object say of a point in time in a zone
struct ZonedInput {
  DateTime local;
  Calendar calendar = Calendar::Iso;
  Zone zone;
  bool hasZone = true, startOfDay = false, utc = false, hasOffset = false, toMinutes = false;
  int64_t offset = 0;

  Int instant(JSRuntime* rt, Choice choice, OffsetUse use) const {
    Int out = 0;
    need(rt, startOfDay    ? temporal::startOfDay(zone, local.date, out)
             : utc         ? instantOf(zone, local, 0, OffsetUse::Use, false, choice, out)
             : !hasOffset  ? instantOf(zone, local, choice, out)
                           : instantOf(zone, local, offset, use, toMinutes, choice, out), "time in this time zone");
    return out;
  }
};
ZonedInput zonedInput(JSRuntime* rt, const Parsed& p) {
  ZonedInput in;
  in.local = {p.date, p.time};
  in.hasZone = !p.zone.empty();
  if (in.hasZone)
    in.zone = zoneOf(rt, p.zone);
  in.calendar = calendarOf(rt, p);
  in.startOfDay = !p.hasTime;
  in.utc = p.utc;
  in.hasOffset = p.hasOffset;
  in.toMinutes = !p.offsetHasSeconds;
  in.offset = p.offset;
  return in;
}

JSTemporal toZoned(JSRuntime* rt, JSVal v, JSVal options = JS_UNDEF) {
  ZonedInput in;
  Choice choice;
  OffsetUse use;
  if (const JSTemporal* const t = asTemporal(v, Kind::ZonedDateTime)) {
    const JSTemporal out = *t;
    disambiguation(rt, optionsOf(rt, options));
    offsetUse(rt, options, OffsetUse::Reject);
    rejects(rt, options);
    return out;
  }
  if (isObjectLike(v)) {
    in.calendar = calendarOf(rt, v);
    Fields f = readFields(rt, in.calendar, v, kDateFields | kTimeFields | bit(kFieldOffset) | bit(kFieldTimeZone), kNeedZone);
    choice = disambiguation(rt, optionsOf(rt, options));
    use = offsetUse(rt, options, OffsetUse::Reject);
    const bool reject = rejects(rt, options);
    in.local.date = dateFrom(rt, in.calendar, f, reject, Kind::PlainDate);
    in.local.time = timeFrom(rt, f, reject);
    in.zone = f.zone;
    in.hasOffset = f.hasField(kFieldOffset);
    in.offset = f.offset;
  } else {
    in = zonedInput(rt, parse(rt, v, kZonedDateTime, Kind::ZonedDateTime));
    choice = disambiguation(rt, optionsOf(rt, options));
    use = offsetUse(rt, options, OffsetUse::Reject);
    rejects(rt, options);
  }
  return zoned(in.instant(rt, choice, use), in.zone, in.calendar);
}

// GetTemporalRelativeToOption; false if there is none
bool relativeTo(JSRuntime* rt, JSVal options, JSTemporal& out) {
  const JSVal v = get(rt, options, "relativeTo");
  if (v == JS_UNDEF)
    return false;
  ZonedInput in;
  if (isObjectLike(v)) {
    if (const JSTemporal* const t = asTemporal(v); t && (t->kind == Kind::ZonedDateTime || t->kind == Kind::PlainDate || t->kind == Kind::PlainDateTime)) {
      out = t->kind == Kind::ZonedDateTime ? *t : plain(Kind::PlainDate, {t->iso.date, {}}, t->calendar);
      return true;
    }
    in.calendar = calendarOf(rt, v);
    Fields f = readFields(rt, in.calendar, v, kDateFields | kTimeFields | bit(kFieldOffset) | bit(kFieldTimeZone), kNeedNothing);
    in.local.date = dateFrom(rt, in.calendar, f, false, Kind::PlainDate);
    in.local.time = timeFrom(rt, f, false);
    in.zone = f.zone;
    in.hasZone = f.hasField(kFieldTimeZone);
    in.hasOffset = f.hasField(kFieldOffset);
    in.offset = f.offset;
  } else {
    in = zonedInput(rt, parse(rt, v, kZonedDateTime | kDateTime, Kind::ZonedDateTime));
  }
  out = in.hasZone ? zoned(in.instant(rt, Choice::Compatible, OffsetUse::Reject), in.zone, in.calendar) : checkedPlain(rt, Kind::PlainDate, {in.local.date, {}}, in.calendar);
  return true;
}

JSTemporal toYearMonth(JSRuntime* rt, JSVal v, JSVal options = JS_UNDEF) {
  constexpr Kind kKind = Kind::PlainYearMonth;
  if (const JSTemporal* const t = asTemporal(v, kKind)) {
    const JSTemporal out = *t;
    rejects(rt, optionsOf(rt, options));
    return out;
  }
  if (isObjectLike(v)) {
    const Calendar calendar = calendarOf(rt, v);
    Fields f = readFields(rt, calendar, v, kYearMonthFields, kNeedNothing);
    const bool reject = rejects(rt, optionsOf(rt, options));
    return plain(kKind, {dateFrom(rt, calendar, f, reject, kKind), {}}, calendar);
  }
  const Parsed p = parse(rt, v, kYearMonth, kKind);
  const Calendar calendar = calendarOf(rt, p);
  rejects(rt, optionsOf(rt, options));
  need(rt, isMonthInLimits(p.date), "month");
  Fields f = fieldsOf(calendar, p.date, kYearMonthFields);
  return plain(kKind, {dateFrom(rt, calendar, f, false, kKind), {}}, calendar);
}

JSTemporal toMonthDay(JSRuntime* rt, JSVal v, JSVal options = JS_UNDEF) {
  constexpr Kind kKind = Kind::PlainMonthDay;
  if (const JSTemporal* const t = asTemporal(v, kKind)) {
    const JSTemporal out = *t;
    rejects(rt, optionsOf(rt, options));
    return out;
  }
  if (isObjectLike(v)) {
    const Calendar calendar = calendarOf(rt, v);
    Fields f = readFields(rt, calendar, v, kDateFields, kNeedNothing);
    const bool reject = rejects(rt, optionsOf(rt, options));
    return plain(kKind, {dateFrom(rt, calendar, f, reject, kKind), {}}, calendar);
  }
  const Parsed p = parse(rt, v, kMonthDay, kKind);
  const Calendar calendar = calendarOf(rt, p);
  rejects(rt, optionsOf(rt, options));
  if (calendar == Calendar::Iso)
    return plain(kKind, {{1972, p.date.month, p.date.day}, {}});
  need(rt, inLimits(p.date), "date");
  Fields f = fieldsOf(calendar, p.date, kMonthDayFields);
  return plain(kKind, {dateFrom(rt, calendar, f, false, kKind), {}}, calendar);
}

// What with() of an object without a time zone takes
void checkPartial(JSRuntime* rt, JSVal v) {
  if (isObjectLike(v)) {
    const JSTemporal* const t = asTemporal(v);
    if ((!t || t->kind == Kind::Instant || t->kind == Kind::Duration) && get(rt, v, "calendar") == JS_UNDEF && get(rt, v, "timeZone") == JS_UNDEF)
      return;
  }
  badType(rt, "with() needs an object with some of the fields, without a calendar or a time zone");
}

// --- Texts ---

std::string textOf(const JSTemporal& t, int digits = kAsNeeded, Show calendar = Show::Auto) {
  std::string out;
  const bool full = calendar == Show::Always || calendar == Show::Critical || t.calendar != Calendar::Iso;
  switch (t.kind) {
  case Kind::Instant:
    addDateTime(out, dateTimeOf(t.ns), digits);
    return out += 'Z';
  case Kind::ZonedDateTime:
    addDateTime(out, wallTime(t.zone, t.ns), digits);
    addRoundedOffset(out, offsetAt(t.zone, t.ns));
    ((out += '[') += zoneName(t.zone)) += ']';
    break;
  case Kind::PlainDate: addDate(out, t.iso.date); break;
  case Kind::PlainTime: addTime(out, t.iso.time, digits); return out;
  case Kind::PlainDateTime: addDateTime(out, t.iso, digits); break;
  case Kind::PlainYearMonth:
    addDate(out, t.iso.date);
    if (!full)
      out.resize(out.size() - 3);
    break;
  case Kind::PlainMonthDay:
    if (full)
      addDate(out, t.iso.date);
    else
      addMonthDay(out, t.iso.date);
    break;
  case Kind::Duration: return durationText(t.duration, digits);
  }
  addCalendar(out, t.calendar, calendar);
  return out;
}

template <Kind K>
JSVal natText(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return giveText(rt, textOf(thisOf(rt, th, K)));
}
template <Kind K>
JSVal natValueOf(JSRuntime* rt, JSVal, const JSVal*, u32) {
  rt->throwTypeError(std::string("Cannot convert a Temporal.") + kKindNames[(size_t)K] + " to a primitive value, use compare(), equals() or toString()");
}
// Of dates, months and days
template <Kind K>
JSVal natDateText(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, K);
  return giveText(rt, textOf(t, kAsNeeded, showCalendar(rt, optionsOf(rt, arg(a, n, 0)))));
}
TextOptions textOptions(JSRuntime* rt, JSVal options, int digits) {
  const Rounding mode = roundingMode(rt, options, Rounding::Trunc);
  const Unit smallest = unitOption(rt, options, "smallestUnit");
  checkUnit(rt, smallest, kTimeUnits);
  need(rt, smallest != Unit::Hour, "smallestUnit");
  return {precisionOf(smallest, digits), mode};
}

// --- Temporal.Duration ---

JSVal natDurationCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  Duration d{};
  for (u32 i = 0; i < 10; i++)
    if (arg(a, n, i) != JS_UNDEF)
      d[i] = toIntegerIfIntegral(rt, a[i]);
  return give(rt, lasting(rt, d));
}
JSVal natDurationFrom(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return give(rt, lasting(rt, toDuration(rt, arg(a, n, 0)))); }
JSVal natDurationCompare(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const Duration one = toDuration(rt, arg(a, n, 0)), two = toDuration(rt, arg(a, n, 1));
  JSTemporal base;
  const bool relative = relativeTo(rt, optionsOf(rt, arg(a, n, 2)), base);
  if (std::equal(one.begin(), one.end(), two.begin()))
    return fromNum(0);
  const Unit largest = larger(largestUnit(one), largestUnit(two));
  Int at[2];
  Span s[2] = {spanOf(one), spanOf(two)};
  for (int i = 0; i < 2; i++) {
    if (relative && base.kind == Kind::ZonedDateTime && isDateUnit(largest)) {
      need(rt, addZoned(base.ns, base.zone, base.calendar, s[i], false, at[i]), "duration");
      continue;
    }
    DateDuration d = s[i].date;
    int64_t days = std::exchange(d.days, 0);
    if (isCalendarUnit(largest)) {
      need(rt, relative, "duration without relativeTo");
      Date later;
      need(rt, addDate(base.calendar, base.iso.date, d, false, later), "duration");
      days += daysOf(later) - daysOf(base.iso.date);
    }
    at[i] = s[i].time + (Int)days * kDay;
    need(rt, signOf(at[i]) * at[i] <= kMaxTime, "duration");
  }
  return fromNum(signOf(at[0] - at[1]));
}
template <int I>
JSVal natDurationPart(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromNum(thisOf(rt, th, Kind::Duration).duration[I]);
}
JSVal natDurationSign(JSRuntime* rt, JSVal th, const JSVal*, u32) { return fromNum(signOf(thisOf(rt, th, Kind::Duration).duration)); }
JSVal natDurationBlank(JSRuntime* rt, JSVal th, const JSVal*, u32) { return signOf(thisOf(rt, th, Kind::Duration).duration) ? JS_FALSE : JS_TRUE; }
JSVal natDurationWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  Duration d = thisOf(rt, th, Kind::Duration).duration;
  if (!isObjectLike(arg(a, n, 0)) || !durationFields(rt, a[0], d))
    badType(rt, "No field of a duration is given");
  return give(rt, lasting(rt, d));
}
JSVal natDurationNegated(JSRuntime* rt, JSVal th, const JSVal*, u32) { return give(rt, lasting(rt, negated(thisOf(rt, th, Kind::Duration).duration))); }
JSVal natDurationAbs(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const Duration d = thisOf(rt, th, Kind::Duration).duration;
  return give(rt, lasting(rt, signOf(d) < 0 ? negated(d) : d));
}
template <bool Subtract>
JSVal natDurationAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Duration one = thisOf(rt, th, Kind::Duration).duration, two = durationArgument(rt, arg(a, n, 0), Subtract);
  const Unit largest = larger(largestUnit(one), largestUnit(two));
  need(rt, !isCalendarUnit(largest), "years, months or weeks in a sum of durations");
  const Int time = spanWithDays(one).time + spanWithDays(two).time;
  need(rt, signOf(time) * time <= kMaxTime, "duration");
  return give(rt, lasting(rt, Span{{}, time}, largest));
}
// Where the duration ends from a date without a time zone
bool plainEnd(const JSTemporal& base, const Duration& d, DateTime& out) {
  const Span s = spanWithDays(d);
  const Int days = floorDiv(s.time, kDay);
  DateDuration by = s.date;
  by.days = (int64_t)days;
  out.time = timeOf((int64_t)(s.time - days * kDay));
  return isValid(by) && addDate(base.calendar, base.iso.date, by, false, out.date);
}
JSVal natDurationRound(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Duration d = thisOf(rt, th, Kind::Duration).duration;
  JSVal text;
  const JSVal options = optionsOr(rt, arg(a, n, 0), "smallestUnit", text);
  Unit largest = unitOption(rt, options, "largestUnit");
  JSTemporal base;
  const bool relative = relativeTo(rt, options, base);
  const int64_t step = roundingIncrement(rt, options);
  const Rounding mode = roundingMode(rt, options, Rounding::HalfExpand);
  Unit smallest = text != JS_UNDEF ? unitNamed(rt, "smallestUnit", text) : unitOption(rt, options, "smallestUnit");
  checkUnit(rt, smallest, kAllUnits);
  need(rt, smallest != Unit::Unset || largest != Unit::Unset, "options: smallestUnit or largestUnit is needed");
  if (smallest == Unit::Unset)
    smallest = Unit::Nanosecond;
  const Unit has = largestUnit(d);
  if (largest >= Unit::Auto)
    largest = larger(has, smallest);
  need(rt, largest <= smallest, "largestUnit");
  checkStep(rt, step, smallest);
  need(rt, step == 1 || largest == smallest || !isDateUnit(smallest), "roundingIncrement");
  Span s;
  if (relative && base.kind == Kind::ZonedDateTime) {
    Int end = 0;
    need(rt, addZoned(base.ns, base.zone, base.calendar, spanOf(d), false, end) && zonedUntil(base.ns, end, base.zone, base.calendar, largest, step, smallest, mode, s), "duration");
    return give(rt, lasting(rt, s, isDateUnit(largest) ? Unit::Hour : largest));
  }
  if (relative) {
    DateTime end;
    need(rt, plainEnd(base, d, end) && spanUntil(base.iso, end, base.calendar, largest, step, smallest, mode, s), "duration");
    return give(rt, lasting(rt, s, largest));
  }
  need(rt, !isCalendarUnit(has) && !isCalendarUnit(largest), "duration without relativeTo");
  s.time = roundTo(spanWithDays(d).time, (Int)step * kUnitNs[(size_t)smallest], mode);
  need(rt, signOf(s.time) * s.time <= kMaxTime, "duration");
  return give(rt, lasting(rt, s, largest));
}
JSVal natDurationTotal(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Duration d = thisOf(rt, th, Kind::Duration).duration;
  JSVal text;
  const JSVal options = optionsOr(rt, arg(a, n, 0), "unit", text);
  JSTemporal base;
  const bool relative = relativeTo(rt, options, base);
  const Unit unit = text != JS_UNDEF ? unitNamed(rt, "unit", text) : unitOption(rt, options, "unit");
  need(rt, unit != Unit::Unset, "unit");
  checkUnit(rt, unit, kAllUnits);
  Span s;
  double total = 0;
  if (relative && base.kind == Kind::ZonedDateTime) {
    Int end = 0;
    need(rt, addZoned(base.ns, base.zone, base.calendar, spanOf(d), false, end), "duration");
    if (isTimeUnit(unit))
      total = quotient(end - base.ns, kUnitNs[(size_t)unit]);
    else
      need(rt, zonedUntil(base.ns, end, base.zone, base.calendar, unit, s) && totalOf(s, end, {wallTime(base.zone, base.ns), base.ns, &base.zone, base.calendar}, unit, total), "duration");
  } else if (relative) {
    DateTime end;
    need(rt, plainEnd(base, d, end), "duration");
    if (compare(base.iso, end)) {
      need(rt, inLimits(base.iso) && inLimits(end), "duration");
      s = spanUntil(base.iso, end, base.calendar, unit);
      need(rt, totalOf(s, utcOf(end), {base.iso, utcOf(base.iso), nullptr, base.calendar}, unit, total), "duration");
    }
  } else {
    need(rt, !isCalendarUnit(largestUnit(d)) && !isCalendarUnit(unit), "duration without relativeTo");
    total = quotient(spanWithDays(d).time, kUnitNs[(size_t)unit]);
  }
  return fromNum(total);
}
JSVal natDurationToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  Duration d = thisOf(rt, th, Kind::Duration).duration;
  const JSVal options = optionsOf(rt, arg(a, n, 0));
  const int digits = fractionalDigits(rt, options);
  const auto [precision, mode] = textOptions(rt, options, digits);
  need(rt, precision.unit != Unit::Minute, "smallestUnit");
  if (precision.unit != Unit::Nanosecond || precision.step != 1) {
    Span s = spanOf(d);
    s.time = roundTo(s.time, (Int)precision.step * kUnitNs[(size_t)precision.unit], mode);
    need(rt, signOf(s.time) * s.time <= kMaxTime && durationOf(s, larger(largestUnit(d), Unit::Second), d), "duration");
  }
  return giveText(rt, durationText(d, precision.digits));
}

// --- Temporal.Instant ---

JSVal natInstantCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return give(rt, instant(nsOfBigInt(rt, arg(a, n, 0)))); }
JSVal natInstantFrom(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return give(rt, instant(toInstant(rt, arg(a, n, 0)))); }
JSVal natInstantFromMs(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return give(rt, instant(nsOfMs(rt, rt->toNumberVal(arg(a, n, 0))))); }
JSVal natInstantCompare(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const Int one = toInstant(rt, arg(a, n, 0)), two = toInstant(rt, arg(a, n, 1));
  return fromNum(signOf(one - two));
}
template <Kind K>
JSVal natEpochMs(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return fromNum((double)(int64_t)floorDiv(thisOf(rt, th, K).ns, 1000000));
}
template <Kind K>
JSVal natEpochNs(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return bigIntOf(rt, thisOf(rt, th, K).ns);
}
template <bool Subtract>
JSVal natInstantAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Int ns = thisOf(rt, th, Kind::Instant).ns;
  const Duration d = durationArgument(rt, arg(a, n, 0), Subtract);
  need(rt, !isDateUnit(largestUnit(d)), "duration: an instant has no days");
  const Int out = ns + spanOf(d).time;
  need(rt, isInstant(out), "instant");
  return give(rt, instant(out));
}
template <bool Since>
JSVal natInstantUntil(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Int one = thisOf(rt, th, Kind::Instant).ns, two = toInstant(rt, arg(a, n, 0));
  const Difference d = differenceOf(rt, arg(a, n, 1), Since, kTimeUnits, false, Unit::Nanosecond, Unit::Second);
  return give(rt, lasting(rt, Span{{}, roundTo(two - one, (Int)d.step * kUnitNs[(size_t)d.smallest], d.mode)}, d.largest, Since));
}
JSVal natInstantRound(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Int ns = thisOf(rt, th, Kind::Instant).ns;
  const RoundTo to = roundToOf(rt, arg(a, n, 0), kTimeUnits);
  checkIncrement(rt, to.step, kDay / kUnitNs[(size_t)to.unit], true);
  return give(rt, instant(roundInstant(ns, (Int)to.step * kUnitNs[(size_t)to.unit], to.mode)));
}
JSVal natInstantEquals(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Int ns = thisOf(rt, th, Kind::Instant).ns;
  return ns == toInstant(rt, arg(a, n, 0)) ? JS_TRUE : JS_FALSE;
}
JSVal natInstantToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Int ns = thisOf(rt, th, Kind::Instant).ns;
  const JSVal options = optionsOf(rt, arg(a, n, 0));
  const int digits = fractionalDigits(rt, options);
  const Rounding mode = roundingMode(rt, options, Rounding::Trunc);
  const Unit smallest = unitOption(rt, options, "smallestUnit");
  const JSVal zoneVal = get(rt, options, "timeZone");
  checkUnit(rt, smallest, kTimeUnits);
  need(rt, smallest != Unit::Hour, "smallestUnit");
  const Precision precision = precisionOf(smallest, digits);
  const Zone zone = zoneVal == JS_UNDEF ? Zone{} : toZone(rt, zoneVal);
  const Int shown = roundInstant(ns, (Int)precision.step * kUnitNs[(size_t)precision.unit], mode);
  std::string out;
  addDateTime(out, wallTime(zone, shown), precision.digits);
  if (zoneVal == JS_UNDEF)
    out += 'Z';
  else
    addRoundedOffset(out, offsetAt(zone, shown));
  return giveText(rt, out);
}
JSVal natInstantToZoned(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Int ns = thisOf(rt, th, Kind::Instant).ns;
  return give(rt, zoned(ns, toZone(rt, arg(a, n, 0)), Calendar::Iso));
}

// --- What the classes with dates and times share ---

enum class Part : u8 {
  CalendarId, Era, EraYear, Year, Month, MonthCode, Day, DayOfWeek, DayOfYear, WeekOfYear, YearOfWeek, DaysInWeek, DaysInMonth, DaysInYear, MonthsInYear, InLeapYear,
  Hour, Minute, Second, Millisecond, Microsecond, Nanosecond
};
JSVal monthCode(JSRuntime* rt, int number, bool leap) {
  const char text[] = {'M', (char)('0' + number / 10), (char)('0' + number % 10), 'L'};
  return fromPtr(TAG_STR, rt->newString(std::string_view(text, 3 + leap)));
}
JSVal calendarPart(JSRuntime* rt, Calendar calendar, const Date& d, Part part) {
  const int64_t days = daysOf(d);
  intl::CalendarYear in;
  const intl::CalendarDay at = intl::calendar_day(calendar, days, in);
  int64_t ofEra = 0;
  switch (part) {
  case Part::Era: {
    const char* const era = intl::era_of(calendar, days, at.year, ofEra);
    return era ? giveText(rt, era) : JS_UNDEF;
  }
  case Part::EraYear: return intl::era_of(calendar, days, at.year, ofEra) ? fromNum((double)ofEra) : JS_UNDEF;
  case Part::Year: return fromNum((double)at.year);
  case Part::Month: return fromNum(at.month);
  case Part::MonthCode: return monthCode(rt, at.number, at.leap);
  case Part::Day: return fromNum(at.day);
  case Part::DayOfYear: return fromNum((double)(days - in.start + 1));
  case Part::DaysInMonth: return fromNum(in.sizes[(size_t)at.month - 1]);
  case Part::DaysInYear: return fromNum(in.days());
  case Part::MonthsInYear: return fromNum(in.months);
  case Part::InLeapYear: return intl::is_leap_year(calendar, in) ? JS_TRUE : JS_FALSE;
  default: return JS_UNDEF;  // the weeks belong to the calendar of ISO 8601
  }
}
template <Kind K, Part P>
JSVal natPart(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSTemporal& t = thisOf(rt, th, K);
  if (P == Part::CalendarId)
    return giveText(rt, std::string(intl::calendar_name(t.calendar)));
  const DateTime local = localOf(t);
  const Date& d = local.date;
  if (t.calendar != Calendar::Iso && P != Part::DayOfWeek && P != Part::DaysInWeek && P < Part::Hour)
    return calendarPart(rt, t.calendar, d, P);
  int64_t weekYear = 0;
  switch (P) {
  case Part::Year: return fromNum((double)d.year);
  case Part::Month: return fromNum(d.month);
  case Part::MonthCode: return monthCode(rt, d.month, false);
  case Part::Day: return fromNum(d.day);
  case Part::DayOfWeek: return fromNum(weekDay(d));
  case Part::DayOfYear: return fromNum(dayOfYear(d));
  case Part::WeekOfYear: return fromNum(weekOfYear(d, weekYear));
  case Part::YearOfWeek: weekOfYear(d, weekYear); return fromNum((double)weekYear);
  case Part::DaysInWeek: return fromNum(7);
  case Part::DaysInMonth: return fromNum(daysInMonth(d.year, d.month));
  case Part::DaysInYear: return fromNum(365 + intl::data::leap(d.year));
  case Part::MonthsInYear: return fromNum(12);
  case Part::InLeapYear: return intl::data::leap(d.year) ? JS_TRUE : JS_FALSE;
  default: return P >= Part::Hour ? fromNum(local.time.v[(int)P - (int)Part::Hour]) : JS_UNDEF;
  }
}

template <JSTemporal (*To)(JSRuntime*, JSVal, JSVal)>
JSVal natFrom(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return give(rt, To(rt, arg(a, n, 0), arg(a, n, 1)));
}
template <JSTemporal (*To)(JSRuntime*, JSVal, JSVal)>
JSVal natCompare(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSTemporal one = To(rt, arg(a, n, 0), JS_UNDEF), two = To(rt, arg(a, n, 1), JS_UNDEF);
  return fromNum(one.kind == Kind::ZonedDateTime ? signOf(one.ns - two.ns) : compare(one.iso, two.iso));
}
template <Kind K, JSTemporal (*To)(JSRuntime*, JSVal, JSVal)>
JSVal natEquals(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal one = thisOf(rt, th, K), two = To(rt, arg(a, n, 0), JS_UNDEF);
  const bool same = K == Kind::ZonedDateTime ? one.ns == two.ns && isSame(one.zone, two.zone) : !compare(one.iso, two.iso);
  return same && one.calendar == two.calendar ? JS_TRUE : JS_FALSE;
}
template <Kind K>
JSVal natWithCalendar(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTemporal t = thisOf(rt, th, K);
  t.calendar = toCalendar(rt, arg(a, n, 0));
  return give(rt, t);
}
template <Kind K, Kind To>
JSVal natTo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSTemporal t = thisOf(rt, th, K);
  if (To == Kind::Instant)
    return give(rt, instant(t.ns));
  const DateTime local = localOf(t);
  if (To == Kind::PlainTime)
    return give(rt, plainTime(local.time));
  if (To == Kind::PlainDateTime)
    return give(rt, plain(To, local, t.calendar));
  if (To == Kind::PlainDate)
    return give(rt, plain(To, {local.date, {}}, t.calendar));
  Fields f = fieldsOf(t.calendar, local.date, kDateFields);
  return give(rt, plain(To, {dateFrom(rt, t.calendar, f, false, To), {}}, t.calendar));
}
// The time zone is not null unless `t` has none
JSTemporal atInstant(const JSTemporal& t, Int ns) { return zoned(ns, t.zone, t.calendar); }

// --- Temporal.PlainTime ---

JSTemporal toPlainTime(JSRuntime* rt, JSVal v, JSVal options) { return plainTime(toTime(rt, v, options)); }

// Arguments that are numbers; those that are missing are 0
template <size_t N>
void numbers(JSRuntime* rt, const JSVal* a, u32 n, u32 first, u32 needed, double (&out)[N]) {
  for (u32 i = 0; i < N; i++)
    out[i] = i >= needed && arg(a, n, first + i) == JS_UNDEF ? 0 : toIntegerWithTruncation(rt, arg(a, n, first + i));
}
Time timeOfNumbers(JSRuntime* rt, const double* v) {
  Time t;
  for (int i = 0; i < 6; i++) {
    need(rt, v[i] >= 0 && v[i] < kTimeLimits[i], "time");
    t.v[i] = (int)v[i];
  }
  return t;
}
Date dateOfNumbers(JSRuntime* rt, double year, double month, double day) {
  Date d;
  need(rt, regulate(clamped(year), clamped(month), clamped(day), true, d), "date");
  return d;
}
JSVal natTimeCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double v[6];
  numbers(rt, a, n, 0, 0, v);
  return give(rt, plainTime(timeOfNumbers(rt, v)));
}
template <bool Subtract>
JSVal natTimeAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const int64_t ns = thisOf(rt, th, Kind::PlainTime).iso.time.ns();
  const Int sum = ns + spanOf(durationArgument(rt, arg(a, n, 0), Subtract)).time;
  return give(rt, plainTime(timeOf((int64_t)(sum - floorDiv(sum, kDay) * kDay))));
}
JSVal natTimeWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  Fields f;
  f.setTime(thisOf(rt, th, Kind::PlainTime).iso.time);
  checkPartial(rt, arg(a, n, 0));
  f = merged(Calendar::Iso, f, readFields(rt, Calendar::Iso, a[0], kTimeFields, kNeedAny));
  return give(rt, plainTime(timeFrom(rt, f, rejects(rt, optionsOf(rt, arg(a, n, 1))))));
}
template <bool Since>
JSVal natTimeUntil(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const int64_t one = thisOf(rt, th, Kind::PlainTime).iso.time.ns(), two = toTime(rt, arg(a, n, 0)).ns();
  const Difference d = differenceOf(rt, arg(a, n, 1), Since, kTimeUnits, false, Unit::Nanosecond, Unit::Hour);
  return give(rt, lasting(rt, Span{{}, roundTo(two - one, (Int)d.step * kUnitNs[(size_t)d.smallest], d.mode)}, d.largest, Since));
}
JSVal natTimeRound(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const DateTime t = thisOf(rt, th, Kind::PlainTime).iso;
  const RoundTo to = roundToOf(rt, arg(a, n, 0), kTimeUnits);
  checkStep(rt, to.step, to.unit);
  return give(rt, plainTime(rounded(t, to.step, to.unit, to.mode).time));
}
JSVal natTimeToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const DateTime t = thisOf(rt, th, Kind::PlainTime).iso;
  const JSVal options = optionsOf(rt, arg(a, n, 0));
  const int digits = fractionalDigits(rt, options);
  const auto [precision, mode] = textOptions(rt, options, digits);
  return giveText(rt, textOf(plainTime(rounded(t, precision.step, precision.unit, mode).time), precision.digits));
}

// --- Temporal.PlainDate ---

JSVal natDateCtorOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double v[3];
  numbers(rt, a, n, 0, 3, v);
  const Calendar calendar = calendarArgument(rt, arg(a, n, 3));
  return give(rt, checkedPlain(rt, Kind::PlainDate, {dateOfNumbers(rt, v[0], v[1], v[2]), {}}, calendar));
}
template <bool Subtract>
JSVal natDateAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTemporal t = thisOf(rt, th, Kind::PlainDate);
  const Span s = spanWithDays(durationArgument(rt, arg(a, n, 0), Subtract));
  DateDuration by = s.date;
  by.days = (int64_t)(s.time / kDay);
  need(rt, addDate(t.calendar, t.iso.date, by, rejects(rt, optionsOf(rt, arg(a, n, 1))), t.iso.date), "date");
  return give(rt, t);
}
JSVal natDateWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTemporal t = thisOf(rt, th, Kind::PlainDate);
  checkPartial(rt, arg(a, n, 0));
  Fields f = merged(t.calendar, fieldsOf(t.calendar, t.iso.date, kDateFields), readFields(rt, t.calendar, a[0], kDateFields, kNeedAny));
  const bool reject = rejects(rt, optionsOf(rt, arg(a, n, 1)));
  t.iso.date = dateFrom(rt, t.calendar, f, reject, Kind::PlainDate);
  return give(rt, t);
}
void checkCalendars(JSRuntime* rt, const JSTemporal& a, const JSTemporal& b) { need(rt, a.calendar == b.calendar, "difference between two calendars"); }
template <bool Since>
JSVal natDateUntil(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal one = thisOf(rt, th, Kind::PlainDate), two = toPlainDate(rt, arg(a, n, 0));
  checkCalendars(rt, one, two);
  const Difference d = differenceOf(rt, arg(a, n, 1), Since, kDateUnits, false, Unit::Day, Unit::Day);
  Span s{dateUntil(one.calendar, one.iso.date, two.iso.date, d.largest)};
  if (s.sign() && (d.smallest != Unit::Day || d.step != 1))
    need(rt, roundSpan(s, utcOf(two.iso), {one.iso, utcOf(one.iso), nullptr, one.calendar}, d.largest, d.step, d.smallest, d.mode), "difference");
  return give(rt, lasting(rt, s, Unit::Day, Since));
}
JSVal natDateToDateTime(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDate);
  const JSVal v = arg(a, n, 0);
  return give(rt, checkedPlain(rt, Kind::PlainDateTime, {t.iso.date, v == JS_UNDEF ? Time{} : toTime(rt, v)}, t.calendar));
}
JSVal natDateToZoned(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDate);
  const JSVal item = arg(a, n, 0), named = isObjectLike(item) ? get(rt, item, "timeZone") : JS_UNDEF;
  const Zone zone = toZone(rt, named == JS_UNDEF ? item : named);
  const JSVal time = named == JS_UNDEF ? JS_UNDEF : get(rt, item, "plainTime");
  Int ns = 0;
  if (time == JS_UNDEF) {
    need(rt, startOfDay(zone, t.iso.date, ns), "date");
  } else {
    const DateTime at{t.iso.date, toTime(rt, time)};
    need(rt, inLimits(at) && instantOf(zone, at, Choice::Compatible, ns), "date");
  }
  return give(rt, zoned(ns, zone, t.calendar));
}

// --- Temporal.PlainDateTime ---

JSVal natDateTimeCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double v[9];
  numbers(rt, a, n, 0, 3, v);
  const Calendar calendar = calendarArgument(rt, arg(a, n, 9));
  const Date date = dateOfNumbers(rt, v[0], v[1], v[2]);
  return give(rt, checkedPlain(rt, Kind::PlainDateTime, {date, timeOfNumbers(rt, v + 3)}, calendar));
}
JSVal natDateTimeWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDateTime);
  checkPartial(rt, arg(a, n, 0));
  Fields f = fieldsOf(t.calendar, t.iso.date, kDateFields);
  f.setTime(t.iso.time);
  f = merged(t.calendar, f, readFields(rt, t.calendar, a[0], kDateFields | kTimeFields, kNeedAny));
  const bool reject = rejects(rt, optionsOf(rt, arg(a, n, 1)));
  const Date date = dateFrom(rt, t.calendar, f, reject, Kind::PlainDate);
  return give(rt, checkedPlain(rt, Kind::PlainDateTime, {date, timeFrom(rt, f, reject)}, t.calendar));
}
JSVal natDateTimeWithTime(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDateTime);
  const JSVal v = arg(a, n, 0);
  return give(rt, checkedPlain(rt, Kind::PlainDateTime, {t.iso.date, v == JS_UNDEF ? Time{} : toTime(rt, v)}, t.calendar));
}
template <bool Subtract>
JSVal natDateTimeAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDateTime);
  const Duration d = durationArgument(rt, arg(a, n, 0), Subtract);
  const bool reject = rejects(rt, optionsOf(rt, arg(a, n, 1)));
  const Span s = spanWithDays(d);
  const Int time = s.time + t.iso.time.ns(), days = floorDiv(time, kDay);
  DateDuration by = s.date;
  by.days = (int64_t)days;
  DateTime out{{}, timeOf((int64_t)(time - days * kDay))};
  need(rt, addDate(t.calendar, t.iso.date, by, reject, out.date), "date");
  return give(rt, checkedPlain(rt, Kind::PlainDateTime, out, t.calendar));
}
template <bool Since>
JSVal natDateTimeUntil(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal one = thisOf(rt, th, Kind::PlainDateTime), two = toPlainDateTime(rt, arg(a, n, 0));
  checkCalendars(rt, one, two);
  const Difference d = differenceOf(rt, arg(a, n, 1), Since, kAllUnits, false, Unit::Nanosecond, Unit::Day);
  Span s;
  need(rt, spanUntil(one.iso, two.iso, one.calendar, d.largest, d.step, d.smallest, d.mode, s), "difference");
  return give(rt, lasting(rt, s, d.largest, Since));
}
JSVal natDateTimeRound(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDateTime);
  const RoundTo to = roundToOf(rt, arg(a, n, 0), kTimeUnits | kOrDay);
  checkDayStep(rt, to);
  return give(rt, checkedPlain(rt, Kind::PlainDateTime, rounded(t.iso, to.step, to.unit, to.mode), t.calendar));
}
JSVal natDateTimeToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDateTime);
  const JSVal options = optionsOf(rt, arg(a, n, 0));
  const Show show = showCalendar(rt, options);
  const int digits = fractionalDigits(rt, options);
  const auto [precision, mode] = textOptions(rt, options, digits);
  return giveText(rt, textOf(checkedPlain(rt, Kind::PlainDateTime, rounded(t.iso, precision.step, precision.unit, mode), t.calendar), precision.digits, show));
}
JSVal natDateTimeToZoned(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::PlainDateTime);
  const Zone zone = toZone(rt, arg(a, n, 0));
  const Choice choice = disambiguation(rt, optionsOf(rt, arg(a, n, 1)));
  Int ns = 0;
  need(rt, instantOf(zone, t.iso, choice, ns), "time in this time zone");
  return give(rt, zoned(ns, zone, t.calendar));
}

// --- Temporal.PlainYearMonth and PlainMonthDay ---

JSVal natYearMonthCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double v[2];
  numbers(rt, a, n, 0, 2, v);
  const Calendar calendar = calendarArgument(rt, arg(a, n, 2));
  const double day = arg(a, n, 3) == JS_UNDEF ? 1 : toIntegerWithTruncation(rt, a[3]);
  return give(rt, checkedPlain(rt, Kind::PlainYearMonth, {dateOfNumbers(rt, v[0], v[1], day), {}}, calendar));
}
JSVal natMonthDayCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double v[2];
  numbers(rt, a, n, 0, 2, v);
  const Calendar calendar = calendarArgument(rt, arg(a, n, 2));
  const double year = arg(a, n, 3) == JS_UNDEF ? 1972 : toIntegerWithTruncation(rt, a[3]);
  return give(rt, checkedPlain(rt, Kind::PlainMonthDay, {dateOfNumbers(rt, year, v[0], v[1]), {}}, calendar));
}
template <Kind K>
JSVal natMonthWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  constexpr bool kDays = K == Kind::PlainMonthDay;
  JSTemporal t = thisOf(rt, th, K);
  checkPartial(rt, arg(a, n, 0));
  Fields f = merged(t.calendar, fieldsOf(t.calendar, t.iso.date, kDays ? kMonthDayFields : kYearMonthFields), readFields(rt, t.calendar, a[0], kDays ? kDateFields : kYearMonthFields, kNeedAny));
  const bool reject = rejects(rt, optionsOf(rt, arg(a, n, 1)));
  t.iso.date = dateFrom(rt, t.calendar, f, reject, K);
  return give(rt, t);
}
// The day is missing in one, the year in the other
template <Kind K>
JSVal natMonthToDate(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  constexpr bool kDays = K == Kind::PlainMonthDay;
  const JSTemporal t = thisOf(rt, th, K);
  if (!isObjectLike(arg(a, n, 0)))
    badType(rt, "An object with the missing field is needed");
  Fields f = merged(t.calendar, fieldsOf(t.calendar, t.iso.date, kDays ? kMonthDayFields : kYearMonthFields), readFields(rt, t.calendar, a[0], bit(kDays ? kFieldYear : kFieldDay), kNeedNothing));
  return give(rt, plain(Kind::PlainDate, {dateFrom(rt, t.calendar, f, false, Kind::PlainDate), {}}, t.calendar));
}
Date firstDay(JSRuntime* rt, const JSTemporal& t) {
  Fields f = fieldsOf(t.calendar, t.iso.date, kYearMonthFields);
  f.set(kFieldDay, 1);
  return dateFrom(rt, t.calendar, f, false, Kind::PlainDate);
}
template <bool Subtract>
JSVal natYearMonthAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTemporal t = thisOf(rt, th, Kind::PlainYearMonth);
  const Span s = spanOf(durationArgument(rt, arg(a, n, 0), Subtract));
  const bool reject = rejects(rt, optionsOf(rt, arg(a, n, 1)));
  need(rt, !s.date.weeks && !s.date.days && !s.time, "duration: a month has no weeks, days or times");
  Date d;
  need(rt, addDate(t.calendar, firstDay(rt, t), s.date, reject, d), "month");
  Fields f = fieldsOf(t.calendar, d, kYearMonthFields);
  t.iso.date = dateFrom(rt, t.calendar, f, reject, Kind::PlainYearMonth);
  return give(rt, t);
}
template <bool Since>
JSVal natYearMonthUntil(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal one = thisOf(rt, th, Kind::PlainYearMonth), two = toYearMonth(rt, arg(a, n, 0));
  checkCalendars(rt, one, two);
  const Difference d = differenceOf(rt, arg(a, n, 1), Since, kDateUnits, true, Unit::Month, Unit::Year);
  Span s;
  if (compare(one.iso, two.iso)) {
    const DateTime from{firstDay(rt, one), {}}, to{firstDay(rt, two), {}};
    s.date = dateUntil(one.calendar, from.date, to.date, d.largest);
    s.date.weeks = s.date.days = 0;
    if (d.smallest != Unit::Month || d.step != 1)
      need(rt, roundSpan(s, utcOf(to), {from, utcOf(from), nullptr, one.calendar}, d.largest, d.step, d.smallest, d.mode), "difference");
  }
  return give(rt, lasting(rt, s, Unit::Day, Since));
}

// --- Temporal.ZonedDateTime ---

JSVal natZonedCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const Int ns = nsOfBigInt(rt, arg(a, n, 0));
  if (!isTag(arg(a, n, 1), TAG_STR))
    badType(rt, "The time zone must be a string");
  const Zone zone = zoneOf(rt, strView(asPtr<JSString>(a[1])));
  return give(rt, zoned(ns, zone, calendarArgument(rt, arg(a, n, 2))));
}
JSVal natZonedZone(JSRuntime* rt, JSVal th, const JSVal*, u32) { return giveText(rt, zoneName(thisOf(rt, th, Kind::ZonedDateTime).zone)); }
JSVal natZonedOffsetNs(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSTemporal& t = thisOf(rt, th, Kind::ZonedDateTime);
  return fromNum((double)offsetAt(t.zone, t.ns));
}
JSVal natZonedOffset(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSTemporal& t = thisOf(rt, th, Kind::ZonedDateTime);
  std::string out;
  addOffset(out, offsetAt(t.zone, t.ns));
  return giveText(rt, out);
}
// The start of the day of a point in time, and of the next one
std::pair<Int, Int> dayOf(JSRuntime* rt, const JSTemporal& t) {
  const Date today = wallTime(t.zone, t.ns).date;
  std::pair<Int, Int> out;
  need(rt, startOfDay(t.zone, today, out.first) && startOfDay(t.zone, addDays(today, 1), out.second), "day");
  return out;
}
JSVal natZonedHours(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto [from, to] = dayOf(rt, thisOf(rt, th, Kind::ZonedDateTime));
  return fromNum(quotient(to - from, kUnitNs[(size_t)Unit::Hour]));
}
JSVal natZonedStart(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  Int ns = 0;
  need(rt, startOfDay(t.zone, wallTime(t.zone, t.ns).date, ns), "day");
  return give(rt, atInstant(t, ns));
}
JSVal natZonedWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  checkPartial(rt, arg(a, n, 0));
  const DateTime local = wallTime(t.zone, t.ns);
  Fields f = fieldsOf(t.calendar, local.date, kDateFields);
  f.setTime(local.time);
  f.offset = offsetAt(t.zone, t.ns);
  f.has |= bit(kFieldOffset);
  f = merged(t.calendar, f, readFields(rt, t.calendar, a[0], kDateFields | kTimeFields | bit(kFieldOffset), kNeedAny));
  const JSVal options = optionsOf(rt, arg(a, n, 1));
  const Choice choice = disambiguation(rt, options);
  const OffsetUse use = offsetUse(rt, options, OffsetUse::Prefer);
  const bool reject = rejects(rt, options);
  DateTime to;
  to.date = dateFrom(rt, t.calendar, f, reject, Kind::PlainDate);
  to.time = timeFrom(rt, f, reject);
  Int ns = 0;
  need(rt, instantOf(t.zone, to, f.offset, use, false, choice, ns), "time in this time zone");
  return give(rt, atInstant(t, ns));
}
JSVal natZonedWithTime(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  const JSVal v = arg(a, n, 0);
  if (v == JS_UNDEF)
    return natZonedStart(rt, th, nullptr, 0);
  const DateTime to{wallTime(t.zone, t.ns).date, toTime(rt, v)};
  Int ns = 0;
  need(rt, instantOf(t.zone, to, Choice::Compatible, ns), "time in this time zone");
  return give(rt, atInstant(t, ns));
}
JSVal natZonedWithZone(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  t.zone = toZone(rt, arg(a, n, 0));
  return give(rt, t);
}
template <bool Subtract>
JSVal natZonedAdd(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  const Duration d = durationArgument(rt, arg(a, n, 0), Subtract);
  const bool reject = rejects(rt, optionsOf(rt, arg(a, n, 1)));
  Int ns = 0;
  need(rt, addZoned(t.ns, t.zone, t.calendar, spanOf(d), reject, ns), "date");
  return give(rt, atInstant(t, ns));
}
template <bool Since>
JSVal natZonedUntil(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal one = thisOf(rt, th, Kind::ZonedDateTime), two = toZoned(rt, arg(a, n, 0));
  checkCalendars(rt, one, two);
  const Difference d = differenceOf(rt, arg(a, n, 1), Since, kAllUnits, false, Unit::Nanosecond, Unit::Hour);
  const bool dates = isDateUnit(d.largest);
  need(rt, !dates || isSame(one.zone, two.zone), "difference in days between two time zones");
  Span s;
  need(rt, one.ns == two.ns || zonedUntil(one.ns, two.ns, one.zone, one.calendar, d.largest, d.step, d.smallest, d.mode, s), "difference");
  return give(rt, lasting(rt, s, dates ? Unit::Hour : d.largest, Since));
}
JSVal natZonedRound(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  const RoundTo to = roundToOf(rt, arg(a, n, 0), kTimeUnits | kOrDay);
  checkDayStep(rt, to);
  Int ns = t.ns;
  if (to.unit == Unit::Day) {
    const auto [from, end] = dayOf(rt, t);  // a date that comes twice can end before this time
    ns = from + roundTo(std::min(t.ns, end - 1) - from, end - from, to.mode);
  } else if (to.unit != Unit::Nanosecond || to.step != 1) {
    const DateTime at = rounded(wallTime(t.zone, t.ns), to.step, to.unit, to.mode);
    need(rt, instantOf(t.zone, at, offsetAt(t.zone, t.ns), OffsetUse::Prefer, false, Choice::Compatible, ns), "time in this time zone");
  }
  need(rt, isInstant(ns), "instant");
  return give(rt, atInstant(t, ns));
}
JSVal natZonedToString(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  static constexpr const char *kOffsets[] = {"auto", "never"}, *kZones[] = {"auto", "never", "critical"};
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  const JSVal options = optionsOf(rt, arg(a, n, 0));
  const Show show = showCalendar(rt, options);
  const int digits = fractionalDigits(rt, options);
  const bool noOffset = choice(rt, options, "offset", kOffsets, 0);
  const Rounding mode = roundingMode(rt, options, Rounding::Trunc);
  const Unit smallest = unitOption(rt, options, "smallestUnit");
  const size_t showZone = choice(rt, options, "timeZoneName", kZones, 0);
  checkUnit(rt, smallest, kTimeUnits);
  need(rt, smallest != Unit::Hour, "smallestUnit");
  const Precision precision = precisionOf(smallest, digits);
  const Int ns = roundInstant(t.ns, (Int)precision.step * kUnitNs[(size_t)precision.unit], mode);
  std::string out;
  addDateTime(out, wallTime(t.zone, ns), precision.digits);
  if (!noOffset)
    addRoundedOffset(out, offsetAt(t.zone, ns));
  if (showZone != 1)
    ((out += showZone ? "[!" : "[") += zoneName(t.zone)) += ']';
  addCalendar(out, t.calendar, show);
  return giveText(rt, out);
}
JSVal natZonedTransition(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  static constexpr const char* kNames[] = {"next", "previous"};
  const JSTemporal t = thisOf(rt, th, Kind::ZonedDateTime);
  JSVal text;
  const JSVal options = optionsOr(rt, arg(a, n, 0), "direction", text);
  size_t direction = 2;
  if (text == JS_UNDEF)
    direction = choice(rt, options, "direction", kNames, 2);
  else if (const std::string_view given = strView(asPtr<JSString>(text)); given == kNames[0] || given == kNames[1])
    direction = given == kNames[1];
  need(rt, direction < 2, "direction");
  int64_t at = 0;
  if (!t.zone.named || !(direction ? t.zone.named->previousChange(-(int64_t)floorDiv(-t.ns, kSecond), at) : t.zone.named->nextChange((int64_t)floorDiv(t.ns, kSecond), at)))
    return JS_NULL;
  const Int ns = (Int)at * kSecond;
  return isInstant(ns) ? give(rt, atInstant(t, ns)) : JS_NULL;
}

// --- toLocaleString() ---

template <Kind K>
JSVal natToLocale(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const JSTemporal t = thisOf(rt, th, K);
  constexpr bool kZoned = K == Kind::ZonedDateTime, kAll = kZoned || K == Kind::Instant || K == Kind::PlainDateTime;
  const OnFrame<JSIntlDateFmt> f(rt, intlDateFormat(rt, arg(a, n, 0), arg(a, n, 1), kAll ? IntlDateKind::Any : K == Kind::PlainTime ? IntlDateKind::Time : IntlDateKind::Date, kAll, kZoned ? &t.zone : nullptr));
  need(rt, !kZoned || t.calendar == Calendar::Iso || t.calendar == f.given.calendar, "calendar for this format");
  const JSTemporal shown = kZoned ? instant(t.ns) : t;
  IntlDateValue v;
  v.temporal = &shown;
  intlHandleDate(rt, f, v);
  return giveText(rt, intlDateText(f, v));
}
JSVal natDurationToLocale(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const Duration d = thisOf(rt, th, Kind::Duration).duration;
  const JSVal format = natIntlDurCtor(rt, JS_UNDEF, a, n);
  intl::Parts out(false);
  asNativeVal<JSIntlDurationFmt, NK_INTL_DUR>(format)->format.format(d, out);
  return giveText(rt, out.text);
}

// --- Temporal.Now ---

Int now() { return (Int)nowUtcMs() * 1000000; }
JSVal natNowZone(JSRuntime* rt, JSVal, const JSVal*, u32) { return giveText(rt, zoneName(systemZoneOf(rt))); }
JSVal natNowInstant(JSRuntime* rt, JSVal, const JSVal*, u32) { return give(rt, instant(now())); }
template <Kind K>
JSVal natNow(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const Zone zone = arg(a, n, 0) == JS_UNDEF ? systemZoneOf(rt) : toZone(rt, a[0]);
  const JSTemporal t = zoned(now(), zone, Calendar::Iso);
  if (K == Kind::ZonedDateTime)
    return give(rt, t);
  DateTime local = localOf(t);
  if (K == Kind::PlainDate)
    local.time = {};
  return give(rt, K == Kind::PlainTime ? plainTime(local.time) : plain(K, local));
}

// --- The classes ---

struct ClassMaker {
  JSRuntime* rt;
  JSObject* ns;

  void tag(JSObject* o, const std::string& text) { setBuiltinPropH(rt, o, rt->propSymToStringTag, fromPtr(TAG_STR, rt->newString(text, !rt->curRealm))); }
  JSObject* make(Kind kind, JSNativeFn ctor, int8_t len, std::initializer_list<BuiltinMethodSpec> statics, std::initializer_list<BuiltinMethodSpec> methods, std::initializer_list<BuiltinAccSpec> parts) {
    const char* const name = kKindNames[(size_t)kind];
    JSObject* const proto = rt->temporalProtos[(size_t)kind] = newBuiltinObjH(rt, rt->objProto);
    JSClosure* const c = mkHiddenCtorH(rt, name, ctor, proto);
    c->flags |= CL_NEW_ONLY;
    c->nativeName = name;
    c->nativeLen = len;
    addBuiltinMethodsH(rt, c->props, statics);
    addBuiltinMethodsH(rt, proto, methods);
    addBuiltinAccsH(rt, proto, parts);
    tag(proto, std::string("Temporal.") + name);
    hideBuiltinClassH(rt, proto);
    setBuiltinPropH(rt, ns, rt->internProp(name), fromPtr(TAG_FUNC, c));
    return proto;
  }
  template <Kind K>
  void addDateParts(bool months = true, bool days = true) {
    JSObject* const o = rt->temporalProtos[(size_t)K];
    addBuiltinAccsH(rt, o, {{"calendarId", natPart<K, Part::CalendarId>, nullptr}, {"monthCode", natPart<K, Part::MonthCode>, nullptr}});
    if (months)
      addBuiltinAccsH(rt, o, {{"era", natPart<K, Part::Era>, nullptr},
                              {"eraYear", natPart<K, Part::EraYear>, nullptr},
                              {"year", natPart<K, Part::Year>, nullptr},
                              {"month", natPart<K, Part::Month>, nullptr},
                              {"daysInMonth", natPart<K, Part::DaysInMonth>, nullptr},
                              {"daysInYear", natPart<K, Part::DaysInYear>, nullptr},
                              {"monthsInYear", natPart<K, Part::MonthsInYear>, nullptr},
                              {"inLeapYear", natPart<K, Part::InLeapYear>, nullptr}});
    if (days)
      addBuiltinAccsH(rt, o, {{"day", natPart<K, Part::Day>, nullptr}});
    if (months && days)
      addBuiltinAccsH(rt, o, {{"dayOfWeek", natPart<K, Part::DayOfWeek>, nullptr},
                              {"dayOfYear", natPart<K, Part::DayOfYear>, nullptr},
                              {"weekOfYear", natPart<K, Part::WeekOfYear>, nullptr},
                              {"yearOfWeek", natPart<K, Part::YearOfWeek>, nullptr},
                              {"daysInWeek", natPart<K, Part::DaysInWeek>, nullptr}});
  }
  template <Kind K>
  void addTimeParts() {
    addBuiltinAccsH(rt, rt->temporalProtos[(size_t)K], {{"hour", natPart<K, Part::Hour>, nullptr},
                                                       {"minute", natPart<K, Part::Minute>, nullptr},
                                                       {"second", natPart<K, Part::Second>, nullptr},
                                                       {"millisecond", natPart<K, Part::Millisecond>, nullptr},
                                                       {"microsecond", natPart<K, Part::Microsecond>, nullptr},
                                                       {"nanosecond", natPart<K, Part::Nanosecond>, nullptr}});
  }
  template <Kind K>
  void finish(JSNativeFn toLocale = natToLocale<K>) {
    JSObject* const o = rt->temporalProtos[(size_t)K];
    addBuiltinMethodsH(rt, o, {{"toJSON", natText<K>}, {"toLocaleString", toLocale}, {"valueOf", natValueOf<K>}});
    hideBuiltinPropsH(rt, o);
  }
  void makeAll();
};

void ClassMaker::makeAll() {
  constexpr Kind kInst = Kind::Instant, kZoned = Kind::ZonedDateTime, kDate = Kind::PlainDate, kClock = Kind::PlainTime, kBoth = Kind::PlainDateTime, kMonth = Kind::PlainYearMonth,
                 kDayOf = Kind::PlainMonthDay, kLength = Kind::Duration;
  make(kInst, natInstantCtor, 1, {{"from", natInstantFrom, 1}, {"fromEpochMilliseconds", natInstantFromMs, 1}, {"fromEpochNanoseconds", natInstantCtor, 1}, {"compare", natInstantCompare, 2}},
       {{"add", natInstantAdd<false>, 1},
        {"subtract", natInstantAdd<true>, 1},
        {"until", natInstantUntil<false>, 1},
        {"since", natInstantUntil<true>, 1},
        {"round", natInstantRound, 1},
        {"equals", natInstantEquals, 1},
        {"toString", natInstantToString},
        {"toZonedDateTimeISO", natInstantToZoned, 1}},
       {{"epochMilliseconds", natEpochMs<kInst>, nullptr}, {"epochNanoseconds", natEpochNs<kInst>, nullptr}});
  finish<kInst>();
  make(kZoned, natZonedCtor, 2, {{"from", natFrom<toZoned>, 1}, {"compare", natCompare<toZoned>, 2}},
       {{"with", natZonedWith, 1},
        {"withPlainTime", natZonedWithTime},
        {"withTimeZone", natZonedWithZone, 1},
        {"withCalendar", natWithCalendar<kZoned>, 1},
        {"add", natZonedAdd<false>, 1},
        {"subtract", natZonedAdd<true>, 1},
        {"until", natZonedUntil<false>, 1},
        {"since", natZonedUntil<true>, 1},
        {"round", natZonedRound, 1},
        {"equals", natEquals<kZoned, toZoned>, 1},
        {"toString", natZonedToString},
        {"startOfDay", natZonedStart},
        {"getTimeZoneTransition", natZonedTransition, 1},
        {"toInstant", natTo<kZoned, kInst>},
        {"toPlainDate", natTo<kZoned, kDate>},
        {"toPlainTime", natTo<kZoned, kClock>},
        {"toPlainDateTime", natTo<kZoned, kBoth>}},
       {{"timeZoneId", natZonedZone, nullptr},
        {"epochMilliseconds", natEpochMs<kZoned>, nullptr},
        {"epochNanoseconds", natEpochNs<kZoned>, nullptr},
        {"hoursInDay", natZonedHours, nullptr},
        {"offsetNanoseconds", natZonedOffsetNs, nullptr},
        {"offset", natZonedOffset, nullptr}});
  addDateParts<kZoned>();
  addTimeParts<kZoned>();
  finish<kZoned>();
  make(kDate, natDateCtorOf, 3, {{"from", natFrom<toPlainDate>, 1}, {"compare", natCompare<toPlainDate>, 2}},
       {{"toPlainYearMonth", natTo<kDate, kMonth>},
        {"toPlainMonthDay", natTo<kDate, kDayOf>},
        {"add", natDateAdd<false>, 1},
        {"subtract", natDateAdd<true>, 1},
        {"with", natDateWith, 1},
        {"withCalendar", natWithCalendar<kDate>, 1},
        {"until", natDateUntil<false>, 1},
        {"since", natDateUntil<true>, 1},
        {"equals", natEquals<kDate, toPlainDate>, 1},
        {"toPlainDateTime", natDateToDateTime},
        {"toZonedDateTime", natDateToZoned, 1},
        {"toString", natDateText<kDate>}},
       {});
  addDateParts<kDate>();
  finish<kDate>();
  make(kClock, natTimeCtor, 0, {{"from", natFrom<toPlainTime>, 1}, {"compare", natCompare<toPlainTime>, 2}},
       {{"add", natTimeAdd<false>, 1},
        {"subtract", natTimeAdd<true>, 1},
        {"with", natTimeWith, 1},
        {"until", natTimeUntil<false>, 1},
        {"since", natTimeUntil<true>, 1},
        {"round", natTimeRound, 1},
        {"equals", natEquals<kClock, toPlainTime>, 1},
        {"toString", natTimeToString}},
       {});
  addTimeParts<kClock>();
  finish<kClock>();
  make(kBoth, natDateTimeCtor, 3, {{"from", natFrom<toPlainDateTime>, 1}, {"compare", natCompare<toPlainDateTime>, 2}},
       {{"with", natDateTimeWith, 1},
        {"withPlainTime", natDateTimeWithTime},
        {"withCalendar", natWithCalendar<kBoth>, 1},
        {"add", natDateTimeAdd<false>, 1},
        {"subtract", natDateTimeAdd<true>, 1},
        {"until", natDateTimeUntil<false>, 1},
        {"since", natDateTimeUntil<true>, 1},
        {"round", natDateTimeRound, 1},
        {"equals", natEquals<kBoth, toPlainDateTime>, 1},
        {"toString", natDateTimeToString},
        {"toZonedDateTime", natDateTimeToZoned, 1},
        {"toPlainDate", natTo<kBoth, kDate>},
        {"toPlainTime", natTo<kBoth, kClock>}},
       {});
  addDateParts<kBoth>();
  addTimeParts<kBoth>();
  finish<kBoth>();
  make(kMonth, natYearMonthCtor, 2, {{"from", natFrom<toYearMonth>, 1}, {"compare", natCompare<toYearMonth>, 2}},
       {{"with", natMonthWith<kMonth>, 1},
        {"add", natYearMonthAdd<false>, 1},
        {"subtract", natYearMonthAdd<true>, 1},
        {"until", natYearMonthUntil<false>, 1},
        {"since", natYearMonthUntil<true>, 1},
        {"equals", natEquals<kMonth, toYearMonth>, 1},
        {"toString", natDateText<kMonth>},
        {"toPlainDate", natMonthToDate<kMonth>, 1}},
       {});
  addDateParts<kMonth>(true, false);
  finish<kMonth>();
  make(kDayOf, natMonthDayCtor, 2, {{"from", natFrom<toMonthDay>, 1}},
       {{"with", natMonthWith<kDayOf>, 1}, {"equals", natEquals<kDayOf, toMonthDay>, 1}, {"toString", natDateText<kDayOf>}, {"toPlainDate", natMonthToDate<kDayOf>, 1}}, {});
  addDateParts<kDayOf>(false, true);
  finish<kDayOf>();
  make(kLength, natDurationCtor, 0, {{"from", natDurationFrom, 1}, {"compare", natDurationCompare, 2}},
       {{"with", natDurationWith, 1},
        {"negated", natDurationNegated},
        {"abs", natDurationAbs},
        {"add", natDurationAdd<false>, 1},
        {"subtract", natDurationAdd<true>, 1},
        {"round", natDurationRound, 1},
        {"total", natDurationTotal, 1},
        {"toString", natDurationToString}},
       {{"years", natDurationPart<0>, nullptr},
        {"months", natDurationPart<1>, nullptr},
        {"weeks", natDurationPart<2>, nullptr},
        {"days", natDurationPart<3>, nullptr},
        {"hours", natDurationPart<4>, nullptr},
        {"minutes", natDurationPart<5>, nullptr},
        {"seconds", natDurationPart<6>, nullptr},
        {"milliseconds", natDurationPart<7>, nullptr},
        {"microseconds", natDurationPart<8>, nullptr},
        {"nanoseconds", natDurationPart<9>, nullptr},
        {"sign", natDurationSign, nullptr},
        {"blank", natDurationBlank, nullptr}});
  finish<kLength>(natDurationToLocale);
  JSObject* const clock = newBuiltinObjH(rt, rt->objProto, false);
  addBuiltinMethodsH(rt, clock, {{"timeZoneId", natNowZone},
                                 {"instant", natNowInstant},
                                 {"plainDateTimeISO", natNow<kBoth>},
                                 {"zonedDateTimeISO", natNow<kZoned>},
                                 {"plainDateISO", natNow<kDate>},
                                 {"plainTimeISO", natNow<kClock>}});
  tag(clock, "Temporal.Now");
  hideBuiltinPropsH(rt, clock);
  setBuiltinPropH(rt, ns, rt->internProp("Now"), fromPtr(TAG_OBJ, clock));
  tag(ns, "Temporal");
  hideBuiltinPropsH(rt, ns);
}

}  // namespace

// Made when something asks for it, in the realm that runs
JSVal JSRuntime::temporalNamespace() {
  if (temporalVal == JS_UNDEF) {
    const bool hadGc = std::exchange(gcEnabled, false);
    const u32 native = std::exchange(nativeRealm, curRealm);
    JSObject* const ns = newBuiltinObjH(this, objProto, false);
    ClassMaker{this, ns}.makeAll();
    temporalVal = fromPtr(TAG_OBJ, ns);
    nativeRealm = native;
    gcEnabled = hadGc;
  }
  return temporalVal;
}

JSVal natDateToTemporalInstant(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const Int ns = nsOfMs(rt, requireDate(rt, th)->ms);
  rt->temporalNamespace();
  return give(rt, instant(ns));
}
