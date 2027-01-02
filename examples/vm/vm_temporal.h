// Dates, times and durations as the Temporal proposal reckons with them, exact to the nanosecond, and their texts (RFC 9557).
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#pragma once

#include "comp/int128.h"
#include "examples/vm/vm_hash.h"
#include "examples/vm/vm_timezone.h"
#include "lib/intl/calendar.h"
#include "lib/intl/decimal.h"
#include "lib/intl/duration.h"

#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace temporal {

using Int = __int128;
using Calendar = intl::Calendar;
using Rounding = intl::Rounding;

enum class Unit : uint8_t { Year, Month, Week, Day, Hour, Minute, Second, Millisecond, Microsecond, Nanosecond, Auto, Unset };
inline constexpr const char* kUnitNames[] = {"year", "month", "week", "day", "hour", "minute", "second", "millisecond", "microsecond", "nanosecond"};
inline constexpr int64_t kSecond = 1000000000, kMinute = 60 * kSecond, kDay = 1440 * kMinute;
inline constexpr int64_t kUnitNs[] = {0, 0, 0, kDay, 60 * kMinute, kMinute, kSecond, 1000000, 1000, 1};
inline constexpr int kMostOfUnit[] = {0, 0, 0, 0, 24, 60, 60, 1000, 1000, 1000};  // limits of roundingIncrement, 0: none
inline constexpr Int kMaxInstant = (Int)100000000 * kDay, kMaxTime = ((Int)1 << 53) * kSecond - 1;

constexpr bool isCalendarUnit(Unit u) { return u < Unit::Day; }
constexpr bool isDateUnit(Unit u) { return u <= Unit::Day; }
constexpr bool isTimeUnit(Unit u) { return u > Unit::Day && u < Unit::Auto; }
constexpr Unit larger(Unit a, Unit b) { return std::min(a, b); }
constexpr Int floorDiv(Int a, Int b) { return a / b - (a % b < 0); }
constexpr int signOf(Int v) { return (v > 0) - (v < 0); }

// --- Rounding ---

// Whether the part behind a multiple counts as another one; `half` compares it with one half, `odd` is said of the multiple
constexpr bool roundsUp(Rounding mode, bool negative, int half, bool odd) {
  switch (mode) {
  case Rounding::Ceil: return !negative;
  case Rounding::Floor: return negative;
  case Rounding::Expand: return true;
  case Rounding::Trunc: return false;
  default: break;
  }
  if (half)
    return half > 0;
  return mode == Rounding::HalfExpand || (mode == Rounding::HalfCeil && !negative) || (mode == Rounding::HalfFloor && negative) || (mode == Rounding::HalfEven && odd);
}
constexpr Int roundTo(Int v, Int step, Rounding mode) {
  const Int a = v < 0 ? -v : v, n = a / step, rest = a % step;
  const Int out = (n + (rest && roundsUp(mode, v < 0, signOf(2 * rest - step), (n & 1) != 0))) * step;
  return v < 0 ? -out : out;
}
// A point in time rounds the same way before and after 1970
constexpr Int roundInstant(Int v, Int step, Rounding mode) {
  const Int n = floorDiv(v, step), rest = v - n * step;
  return (n + (rest && roundsUp(mode, false, signOf(2 * rest - step), (n & 1) != 0))) * step;
}
constexpr Rounding negated(Rounding mode) {
  switch (mode) {
  case Rounding::Ceil: return Rounding::Floor;
  case Rounding::Floor: return Rounding::Ceil;
  case Rounding::HalfCeil: return Rounding::HalfFloor;
  case Rounding::HalfFloor: return Rounding::HalfCeil;
  default: return mode;
  }
}
// The number nearest to n / d
inline double quotient(Int n, Int d) {
  const bool negative = (n < 0) != (d < 0);
  n = n < 0 ? -n : n;
  d = d < 0 ? -d : d;
  Int q = n / d, rest = n % d;
  int shift = 0;
  for (; rest && q < ((Int)1 << 60); shift++) {
    rest *= 2;
    q = 2 * q + (rest >= d ? 1 : 0);
    rest -= rest >= d ? d : 0;
  }
  const double out = std::ldexp((double)(q | (rest ? 1 : 0)), -shift);
  return negative ? -out : out;
}

// --- Dates and times of the ISO calendar ---

struct Date {
  int64_t year = 1972;
  int month = 1, day = 1;
  friend constexpr int compare(const Date& a, const Date& b) {
    return a.year != b.year ? signOf(a.year - b.year) : a.month != b.month ? signOf(a.month - b.month) : signOf(a.day - b.day);
  }
};
struct Time {
  int v[6] = {};  // hour, minute, second, and the three parts of the second
  constexpr int64_t ns() const { return ((((v[0] * 60ll + v[1]) * 60 + v[2]) * 1000 + v[3]) * 1000 + v[4]) * 1000 + v[5]; }
  constexpr int subSecond() const { return (v[3] * 1000 + v[4]) * 1000 + v[5]; }
};
struct DateTime {
  Date date;
  Time time;
  friend constexpr int compare(const DateTime& a, const DateTime& b) {
    const int d = compare(a.date, b.date);
    return d ? d : signOf(a.time.ns() - b.time.ns());
  }
};
inline constexpr int kTimeLimits[] = {24, 60, 60, 1000, 1000, 1000};

constexpr int64_t daysOf(const Date& d) { return intl::data::civil_days(d.year, d.month, d.day); }
inline Date dateOf(int64_t days) {
  constexpr int64_t kFar = 400000000000;  // past all limits
  int32_t y = 0, m = 0, d = 0;
  vmCivilFromDays(std::clamp(days, -kFar, kFar), y, m, d);
  return {y, m, d};
}
inline Date addDays(const Date& d, int64_t days) { return dateOf(daysOf(d) + days); }
// Within a day
constexpr Time timeOf(int64_t ns) {
  const int64_t us = ns / 1000, ms = us / 1000, s = ms / 1000, m = s / 60;
  return {{(int)(m / 60), (int)(m % 60), (int)(s % 60), (int)(ms % 1000), (int)(us % 1000), (int)(ns % 1000)}};
}
constexpr Int utcOf(const DateTime& t) { return (Int)daysOf(t.date) * kDay + t.time.ns(); }
inline DateTime dateTimeOf(Int ns) {
  const Int days = floorDiv(ns, kDay);
  return {dateOf((int64_t)days), timeOf((int64_t)(ns - days * kDay))};
}
constexpr int daysInMonth(int64_t year, int month) {
  return month == 2 ? 28 + intl::data::leap(year) : 30 + ((month + (month > 7)) & 1);
}
constexpr bool isValid(const Date& d) { return d.month >= 1 && d.month <= 12 && d.day >= 1 && d.day <= daysInMonth(d.year, d.month); }
constexpr bool isInstant(Int ns) { return ns >= -kMaxInstant && ns <= kMaxInstant; }
constexpr bool inLimits(const DateTime& t) {
  const Int ns = utcOf(t);
  return ns > -kMaxInstant - kDay && ns < kMaxInstant + kDay;
}
constexpr bool inLimits(const Date& d) { return inLimits({d, {{12}}}); }
constexpr bool isMonthInLimits(const Date& d) {
  const int64_t m = d.year * 12 + d.month;
  return m >= -271821ll * 12 + 4 && m <= 275760ll * 12 + 9;
}
constexpr Date monthOf(int64_t year, int64_t month) {  // the month may be any number
  const int64_t m = year * 12 + month - 1;
  const int64_t y = intl::data::floor_div(m, 12);
  return {y, (int)(m - y * 12) + 1, 1};
}
constexpr int weekDay(const Date& d) {  // Monday is 1
  const int64_t n = daysOf(d) + 3;
  return (int)(n - intl::data::floor_div(n, 7) * 7) + 1;
}
constexpr int dayOfYear(const Date& d) { return (int)(daysOf(d) - daysOf({d.year, 1, 1})) + 1; }
// The week of ISO 8601, and its year: that of its Thursday
inline int weekOfYear(const Date& d, int64_t& year) {
  const Date thursday = addDays(d, 4 - weekDay(d));
  year = thursday.year;
  return (dayOfYear(thursday) - 1) / 7 + 1;
}
// False if the date has to be valid and is not
constexpr bool regulate(int64_t year, int64_t month, int64_t day, bool reject, Date& out) {
  const int m = (int)std::clamp<int64_t>(month, 1, 12);
  out = {year, m, (int)std::clamp<int64_t>(day, 1, daysInMonth(year, m))};
  return !reject || (out.month == month && out.day == day);
}
// Rounds the time of a day, which may end it
inline DateTime rounded(const DateTime& t, int64_t step, Unit unit, Rounding mode) {
  const int64_t ns = (int64_t)roundTo(t.time.ns(), (Int)step * kUnitNs[(int)unit], mode);
  return {addDays(t.date, ns / kDay), timeOf(ns % kDay)};
}

// --- Time zones ---

struct Zone {
  const VmTimeZone* named = nullptr;  // VmTimeZone::find() keeps it
  int minutes = 0;                    // else the offset
};
inline const VmTimeZone* zoneNamed(std::string_view id) { return VmTimeZone::find(id).get(); }

inline int64_t offsetAt(const Zone& z, Int ns) { return z.named ? z.named->at((int64_t)floorDiv(ns, kSecond)).seconds * kSecond : z.minutes * kMinute; }
inline DateTime wallTime(const Zone& z, Int ns) { return dateTimeOf(ns + offsetAt(z, ns)); }

// The points in time at which the clocks of a zone show a time, in order. `gap`: when they leapt past it, if there is none
inline std::vector<Int> instantsOf(const Zone& z, const DateTime& t, Int* gap = nullptr) {
  const Int local = utcOf(t);
  if (!z.named)
    return {local - z.minutes * kMinute};
  std::vector<Int> out;
  const int64_t sec = (int64_t)floorDiv(local, kSecond), end = sec + 86400 * 2;
  int64_t from = sec - 86400 * 2, next = 0;
  for (bool more = true; more && from < end; from = next) {
    more = z.named->nextChange(from, next);
    const int64_t offset = z.named->at(from).seconds, at = sec - offset;
    if (at >= from && (!more || at < next))
      out.push_back(local - offset * kSecond);
    else if (gap && out.empty() && more && at >= next && sec - z.named->at(next).seconds < next)
      *gap = (Int)next * kSecond;
  }
  return out;
}

enum class Choice : uint8_t { Compatible, Earlier, Later, Reject };
inline constexpr const char* kChoiceNames[] = {"compatible", "earlier", "later", "reject"};

inline bool instantOf(const Zone& z, const DateTime& t, Choice choice, Int& out) {
  Int gap = 0;
  const std::vector<Int> found = instantsOf(z, t, &gap);
  for (const Int ns : found)
    if (!isInstant(ns))
      return false;
  if (found.size() != 1 && choice == Choice::Reject)
    return false;
  if (!found.empty())
    out = choice == Choice::Later ? found.back() : found.front();
  else
    out = utcOf(t) - offsetAt(z, choice == Choice::Earlier ? gap : gap - 1);
  return isInstant(out);
}
inline bool startOfDay(const Zone& z, const Date& d, Int& out) {
  Int gap = 0;
  const std::vector<Int> found = instantsOf(z, {d, {}}, &gap);
  out = found.empty() ? gap : found.front();
  return isInstant(out);
}
// Time zones are equal by their primary names
inline std::string_view primaryName(std::string_view name) {
  if (VmTimeZone::isUtc(name))
    return "UTC";
#if LIB_INTL_ZONES
  size_t other = ~size_t{0};
  intl::each_text(intl::data::kOtherZoneNames, [&](size_t i, std::string_view known) { return known == name && (other = intl::data::kZoneOfOther[i], true); });
  if (other != ~size_t{0})
    intl::each_text(intl::data::kZoneNames, [&](size_t i, std::string_view known) { return i == other && (name = known, true); });
#endif
  return name;
}
inline bool isSame(const Zone& a, const Zone& b) {
  if (!a.named || !b.named)
    return a.named == b.named && a.minutes == b.minutes;
  // The database of this system can have a zone of its own where others have a link
  return a.named == b.named || (primaryName(a.named->name) == primaryName(b.named->name) && a.named->isSameTime(*b.named));
}

// How an offset in a text goes with that of the zone
enum class OffsetUse : uint8_t { Prefer, Use, Ignore, Reject };
inline constexpr const char* kOffsetUseNames[] = {"prefer", "use", "ignore", "reject"};
inline bool instantOf(const Zone& z, const DateTime& t, int64_t offset, OffsetUse use, bool toMinutes, Choice choice, Int& out) {
  if (use == OffsetUse::Ignore)
    return instantOf(z, t, choice, out);
  const Int local = utcOf(t);
  if (use == OffsetUse::Use) {
    out = local - offset;
    return isInstant(out);
  }
  if (std::abs(daysOf(t.date)) > 100000000)
    return false;
  for (const Int ns : instantsOf(z, t)) {
    if (!isInstant(ns))
      return false;
    if (local - ns == offset || (toMinutes && roundTo(local - ns, kMinute, Rounding::HalfExpand) == offset)) {
      out = ns;
      return true;
    }
  }
  return use != OffsetUse::Reject && instantOf(z, t, choice, out);
}

// --- Durations ---

using Duration = intl::Duration;  // in the order of Unit
struct DateDuration {
  int64_t years = 0, months = 0, weeks = 0, days = 0;
  constexpr int sign() const { return years ? signOf(years) : months ? signOf(months) : weeks ? signOf(weeks) : signOf(days); }
};
struct Span {  // an Internal Duration Record
  DateDuration date;
  Int time = 0;
  constexpr int sign() const { return date.sign() ? date.sign() : signOf(time); }
};

inline bool isValid(const DateDuration& d) { return intl::is_valid(Duration{{(double)d.years, (double)d.months, (double)d.weeks, (double)d.days}}); }
constexpr int signOf(const Duration& d) {
  for (const double v : d)
    if (v)
      return v > 0 ? 1 : -1;
  return 0;
}
constexpr Unit largestUnit(const Duration& d) {
  int i = 0;
  while (i < 9 && !d[i])
    i++;
  return (Unit)i;
}
constexpr Duration negated(Duration d) {
  for (double& v : d)
    v = v ? -v : 0;
  return d;
}
// The days stay apart from the time
inline Span spanOf(const Duration& d) {
  Span out{{(int64_t)d[0], (int64_t)d[1], (int64_t)d[2], (int64_t)d[3]}};
  for (int i = 4; i < 10; i++)
    out.time += (Int)d[i] * kUnitNs[i];
  return out;
}
inline Span spanWithDays(const Duration& d) {  // days of 24 hours are in the time
  Span out = spanOf(d);
  out.time += (Int)out.date.days * kDay;
  out.date.days = 0;
  return out;
}
inline bool durationOf(const Span& s, Unit largest, Duration& out) {
  const int sign = signOf(s.time);
  Int rest = s.time * sign;
  out = {{(double)s.date.years, (double)s.date.months, (double)s.date.weeks}};
  const int first = std::max((int)largest, (int)Unit::Day);
  for (int i = first; i < 10; i++) {
    out[i] = (double)(rest / kUnitNs[i]);
    out[i] = out[i] ? out[i] * sign : 0;
    rest %= kUnitNs[i];
  }
  out[3] += (double)s.date.days;
  return intl::is_valid(out);
}

// --- Reckoning with calendars ---

// The month of `year` with the name of one in another year, or the one that stands for it; 0 to refuse that
inline int constrainedMonth(Calendar calendar, const intl::CalendarYear& year, int number, bool leap, bool reject) {
  const int month = intl::find_month(year, number, leap);
  if (month || reject)
    return month;
  return intl::find_month(year, number + (calendar == Calendar::Hebrew), false);  // the common Adar, else the month before
}
inline constexpr int64_t kMostYears = 400000, kMostMonths = 13 * kMostYears;  // past all limits

inline bool addCalendarDate(Calendar calendar, const Date& d, const DateDuration& by, bool reject, Date& out) {
  intl::CalendarYear in;
  const intl::CalendarDay from = intl::calendar_day(calendar, daysOf(d), in);
  int64_t year = from.year + by.years;
  if (std::abs(year) > kMostYears || std::abs(by.months) > 2 * kMostMonths)
    return false;
  in = intl::calendar_year(calendar, year);
  int month = constrainedMonth(calendar, in, from.number, from.leap, reject);
  if (!month)
    return false;
  if (by.months) {
    const int64_t at = intl::calendar_months_before(calendar, year) + month - 1 + by.months;
    year = intl::calendar_year_of_month(calendar, at);
    month = (int)(at - intl::calendar_months_before(calendar, year)) + 1;
    in = intl::calendar_year(calendar, year);
  }
  const int day = std::min<int>(from.day, in.sizes[(size_t)month - 1]);
  if (reject && day != from.day)
    return false;
  out = dateOf(intl::days_of(in, month, day) + by.days + 7 * by.weeks);
  return inLimits(out);
}
inline bool addDate(Calendar calendar, const Date& d, const DateDuration& by, bool reject, Date& out) {
  if (calendar != Calendar::Iso)
    return addCalendarDate(calendar, d, by, reject, out);
  const Date month = monthOf(d.year + by.years, d.month + by.months);
  if (!regulate(month.year, month.month, d.day, reject, out))
    return false;
  out = addDays(out, by.days + 7 * by.weeks);
  return inLimits(out);
}

// --- Dates from the fields of a calendar ---

// The day with a year, a month by its place and a day; false if it does not exist and `reject` says so
inline bool dateOfCalendar(Calendar calendar, int64_t year, int64_t month, int64_t day, bool reject, Date& out) {
  if (std::abs(year) > kMostYears)
    return false;
  const intl::CalendarYear in = intl::calendar_year(calendar, year);
  const int m = (int)std::clamp<int64_t>(month, 1, in.months), d = (int)std::clamp<int64_t>(day, 1, in.sizes[(size_t)m - 1]);
  out = dateOf(intl::days_of(in, m, d));
  return !reject || (m == month && d == day);
}
// The day that stands for a day of a month with a name: the last one up to 1972, else the first one after it
inline bool dateOfMonthDay(Calendar calendar, int number, bool leap, int64_t day, bool reject, Date& out) {
  constexpr int kMostLunarDays = 30;
  if (day > kMostLunarDays && intl::is_lunar(calendar) && !reject)
    day = kMostLunarDays;
  const int64_t first = daysOf({1900, 1, 1}), middle = daysOf({1973, 1, 1}), last = daysOf({2036, 1, 1});
  intl::CalendarYear in;
  const int64_t year = intl::calendar_day(calendar, middle - 1, in).year;
  int most = 0;
  const auto search = [&](int step) {
    for (int64_t y = step < 0 ? year : year - 1;; y += step) {
      in = intl::calendar_year(calendar, y);
      if (step < 0 ? in.start + in.days() <= first : in.start >= last)
        return false;
      const int month = intl::find_month(in, number, leap);
      if (!month)
        continue;
      most = std::max<int>(most, in.sizes[(size_t)month - 1]);
      if (day > in.sizes[(size_t)month - 1])
        continue;
      const int64_t at = intl::days_of(in, month, (int)day);
      if (step < 0 ? at >= first && at < middle : at >= middle && at < last)
        return out = dateOf(at), true;
    }
  };
  if (search(-1) || search(1))
    return true;
  if (reject)
    return false;
  // That month has not had as many days, as far as is known, or there was none
  if (leap && (!most || intl::is_lunar(calendar)))
    return dateOfMonthDay(calendar, number, false, day, false, out);
  day = most;
  return search(-1) || search(1);
}

// Whether `year, month, day`, which need not exist, is past the target
constexpr bool isPast(int sign, int64_t year, int month, int day, const Date& target) { return compare(Date{year, month, day}, target) * sign > 0; }

inline DateDuration calendarDateUntil(Calendar calendar, const Date& a, const Date& b, int sign, Unit largest) {
  DateDuration out;
  intl::CalendarYear in, to;
  const intl::CalendarDay from = intl::calendar_day(calendar, daysOf(a), in), until = intl::calendar_day(calendar, daysOf(b), to);
  const auto isPast = [&](int month, int ofUntil) { return (month != ofUntil ? signOf(month - ofUntil) : signOf(from.day - until.day)) == sign; };
  int64_t start = daysOf(a);
  if (largest <= Unit::Month) {
    if (largest == Unit::Year) {
      out.years = until.year - from.year;
      if (out.years && (isPast(2 * from.number + from.leap, 2 * until.number + until.leap) || isPast(constrainedMonth(calendar, to, from.number, from.leap, false), until.month)))
        out.years -= sign;
    }
    int64_t year = from.year + out.years;
    in = intl::calendar_year(calendar, year);
    int64_t month = intl::calendar_months_before(calendar, year) + constrainedMonth(calendar, in, from.number, from.leap, false) - 1;
    out.months = intl::calendar_months_before(calendar, until.year) + until.month - 1 - month;
    if (out.months && isPast(0, 0))
      out.months -= sign;
    month += out.months;
    year = intl::calendar_year_of_month(calendar, month);
    in = intl::calendar_year(calendar, year);
    month -= intl::calendar_months_before(calendar, year);
    start = intl::days_of(in, (int)month + 1, std::min<int>(from.day, in.sizes[(size_t)month]));
  }
  out.days = daysOf(b) - start;
  if (largest == Unit::Week) {
    out.weeks = out.days / 7;
    out.days %= 7;
  }
  return out;
}
inline DateDuration dateUntil(Calendar calendar, const Date& a, const Date& b, Unit largest) {
  DateDuration out;
  const int sign = -compare(a, b);
  if (!sign)
    return out;
  if (calendar != Calendar::Iso)
    return calendarDateUntil(calendar, a, b, sign, largest);
  if (largest == Unit::Year) {
    out.years = b.year - a.year;
    if (out.years && isPast(sign, b.year, a.month, a.day, b))
      out.years -= sign;
  }
  if (largest <= Unit::Month) {
    out.months = (b.year - a.year - out.years) * 12 + b.month - a.month;
    if (out.months && isPast(sign, b.year, b.month, a.day, b))
      out.months -= sign;
  }
  const Date month = monthOf(a.year + out.years, a.month + out.months);
  Date from;
  regulate(month.year, month.month, a.day, false, from);
  out.days = daysOf(b) - daysOf(from);
  if (largest == Unit::Week) {
    out.weeks = out.days / 7;
    out.days %= 7;
  }
  return out;
}

// --- Differences, rounded from a starting point ---

struct Start {
  DateTime local;
  Int ns = 0;
  const Zone* zone = nullptr;  // null: for dates without one
  Calendar calendar = Calendar::Iso;

  bool after(const DateDuration& by, Int& out) const {
    Date d;
    return addDate(calendar, local.date, by, false, d) && at(d, out);
  }
  bool at(const Date& d, Int& out) const {
    if (zone)
      return instantOf(*zone, {d, local.time}, Choice::Compatible, out);
    out = utcOf({d, local.time});
    return true;
  }
};

struct Nudge {
  Span span;
  Int ns = 0;
  bool expanded = false;
  double total = 0;
};

struct NudgeWindow {
  int64_t r1 = 0, r2 = 0;
  DateDuration from, to;
  Int fromNs = 0, toNs = 0;
};
inline bool nudgeWindow(int sign, const DateDuration& d, const Start& start, int64_t step, Unit unit, bool shifted, NudgeWindow& out) {
  const auto trunc = [&](int64_t v) { return v / step * step + (shifted ? step * sign : 0); };
  out.from = d;
  switch (unit) {
  case Unit::Year:
    out.r1 = trunc(d.years);
    out.from = {out.r1};
    break;
  case Unit::Month:
    out.r1 = trunc(d.months);
    out.from = {d.years, out.r1};
    break;
  case Unit::Week: {
    Date first;
    if (!addDate(start.calendar, start.local.date, {d.years, d.months}, false, first))
      return false;
    shifted = false;
    out.r1 = trunc(d.weeks + dateUntil(start.calendar, first, addDays(first, d.days), Unit::Week).weeks);
    out.from = {d.years, d.months, out.r1};
    break;
  }
  default:
    shifted = false;
    out.r1 = trunc(d.days);
    out.from.days = out.r1;
  }
  out.r2 = out.r1 + step * sign;
  out.to = out.from;
  (unit == Unit::Year ? out.to.years : unit == Unit::Month ? out.to.months : unit == Unit::Week ? out.to.weeks : out.to.days) = out.r2;
  if (!isValid(out.from) || !isValid(out.to))
    return false;
  out.fromNs = start.ns;
  const DateDuration& f = out.from;
  return (!(f.years || f.months || f.weeks || f.days) || start.after(f, out.fromNs)) && start.after(out.to, out.toNs);
}
inline bool nudgeToCalendar(int sign, const Span& s, Int dest, const Start& start, int64_t step, Unit unit, Rounding mode, Nudge& out) {
  NudgeWindow w;
  const auto inside = [&] { return sign > 0 ? w.fromNs <= dest && dest <= w.toNs : w.toNs <= dest && dest <= w.fromNs; };
  if (!nudgeWindow(sign, s.date, start, step, unit, false, w))
    return false;
  if (!inside()) {
    if (!nudgeWindow(sign, s.date, start, step, unit, true, w))
      return false;
    out.expanded = true;
  }
  const Int all = signOf(w.toNs - w.fromNs) * (w.toNs - w.fromNs), part = signOf(dest - w.fromNs) * (dest - w.fromNs);
  if (!all)
    return false;
  out.total = quotient((Int)w.r1 * all + part * step * sign, all);
  const bool up = part == all || (part && roundsUp(mode, sign < 0, signOf(2 * part - all), (w.r1 / step) & 1));
  out.expanded |= up;
  out.span = {up ? w.to : w.from};
  out.ns = up ? w.toNs : w.fromNs;
  return true;
}
inline bool nudgeToZonedTime(int sign, const Span& s, const Start& start, int64_t step, Unit unit, Rounding mode, Nudge& out) {
  Date day;
  Int from = 0, to = 0;
  if (!addDate(start.calendar, start.local.date, s.date, false, day) || !start.at(day, from) || !start.at(addDays(day, sign), to))
    return false;
  const Int length = (Int)step * kUnitNs[(int)unit], past = roundTo(s.time, length, mode) - (to - from);
  out.expanded = signOf(past) != -sign;
  out.span = {s.date, out.expanded ? roundTo(past, length, mode) : past + (to - from)};
  if (out.expanded)
    out.span.date.days += sign;
  out.ns = out.span.time + (out.expanded ? to : from);
  return true;
}
inline bool nudgeToTime(const Span& s, Int dest, Unit largest, int64_t step, Unit unit, Rounding mode, Nudge& out) {
  const Int time = s.time + (Int)s.date.days * kDay, to = roundTo(time, (Int)step * kUnitNs[(int)unit], mode);
  const Int days = to / kDay;
  if (signOf(to) * to > kMaxTime)
    return false;
  out.expanded = signOf(days - time / kDay) == signOf(time);
  out.ns = dest + to - time;
  out.span = {s.date, to};
  out.span.date.days = 0;
  if (isDateUnit(largest)) {
    out.span.date.days = (int64_t)days;
    out.span.time -= days * kDay;
  }
  return true;
}
// Carries what has become a whole larger unit
inline bool bubble(int sign, Span& s, Int ns, const Start& start, Unit largest, Unit smallest) {
  for (int i = (int)smallest - 1; i >= (int)largest; i--) {
    const Unit unit = (Unit)i;
    if (unit == Unit::Week && largest != Unit::Week)
      continue;
    DateDuration to{s.date.years, s.date.months, s.date.weeks + sign};
    if (unit == Unit::Year)
      to = {s.date.years + sign};
    else if (unit == Unit::Month)
      to = {s.date.years, s.date.months + sign};
    Int end = 0;
    if (!isValid(to) || !start.after(to, end))
      return false;
    if (signOf(ns - end) == -sign)
      return true;
    s = {to};
  }
  return true;
}
inline bool roundSpan(Span& s, Int dest, const Start& start, Unit largest, int64_t step, Unit smallest, Rounding mode) {
  const int sign = s.sign() < 0 ? -1 : 1;
  Nudge n;
  if (!(isCalendarUnit(smallest) || (start.zone && smallest == Unit::Day) ? nudgeToCalendar(sign, s, dest, start, step, smallest, mode, n)
        : start.zone                                                      ? nudgeToZonedTime(sign, s, start, step, smallest, mode, n)
                                                                          : nudgeToTime(s, dest, largest, step, smallest, mode, n)))
    return false;
  s = n.span;
  return !n.expanded || smallest == Unit::Week || bubble(sign, s, n.ns, start, largest, larger(smallest, Unit::Day));
}
inline bool totalOf(const Span& s, Int dest, const Start& start, Unit unit, double& out) {
  if (!isCalendarUnit(unit) && !(start.zone && unit == Unit::Day)) {
    out = quotient(s.time + (Int)s.date.days * kDay, kUnitNs[(int)unit]);
    return true;
  }
  Nudge n;
  if (!nudgeToCalendar(s.sign() < 0 ? -1 : 1, s, dest, start, 1, unit, Rounding::Trunc, n))
    return false;
  out = n.total;
  return true;
}

// Between two times without a zone
inline Span spanUntil(const DateTime& a, const DateTime& b, Calendar calendar, Unit largest) {
  Span out;
  out.time = b.time.ns() - a.time.ns();
  Date to = b.date;
  const int sign = signOf(out.time);
  if (sign && sign == compare(a.date, b.date)) {
    to = addDays(to, sign);
    out.time -= sign * kDay;
  }
  out.date = dateUntil(calendar, a.date, to, larger(Unit::Day, largest));
  if (!isDateUnit(largest)) {
    out.time += (Int)out.date.days * kDay;
    out.date.days = 0;
  }
  return out;
}
inline bool spanUntil(const DateTime& a, const DateTime& b, Calendar calendar, Unit largest, int64_t step, Unit smallest, Rounding mode, Span& out) {
  out = {};
  if (!compare(a, b))
    return true;
  if (!inLimits(a) || !inLimits(b))
    return false;
  out = spanUntil(a, b, calendar, largest);
  return (smallest == Unit::Nanosecond && step == 1) || roundSpan(out, utcOf(b), {a, utcOf(a), nullptr, calendar}, largest, step, smallest, mode);
}

// Between two points in time in a zone
inline bool zonedUntil(Int a, Int b, const Zone& z, Calendar calendar, Unit largest, Span& out) {
  out = {};
  const DateTime from = wallTime(z, a), to = wallTime(z, b);
  if (!compare(from.date, to.date)) {
    out.time = b - a;
    return true;
  }
  const int sign = b < a ? 1 : -1;
  int shift = signOf(to.time.ns() - from.time.ns()) == sign;
  Date day;
  do {
    Int ns = 0;
    day = addDays(to.date, shift * sign);
    if (!instantOf(z, {day, from.time}, Choice::Compatible, ns))
      return false;
    out.time = b - ns;
  } while (signOf(out.time) == sign && ++shift <= (sign < 0 ? 2 : 1));
  out.date = dateUntil(calendar, from.date, day, larger(largest, Unit::Day));
  return true;
}
inline bool zonedUntil(Int a, Int b, const Zone& z, Calendar calendar, Unit largest, int64_t step, Unit smallest, Rounding mode, Span& out) {
  if (isTimeUnit(largest)) {
    out = {{}, roundTo(b - a, (Int)step * kUnitNs[(int)smallest], mode)};
    return true;
  }
  return zonedUntil(a, b, z, calendar, largest, out) &&
         ((smallest == Unit::Nanosecond && step == 1) || roundSpan(out, b, {wallTime(z, a), a, &z, calendar}, largest, step, smallest, mode));
}
inline bool addZoned(Int ns, const Zone& z, Calendar calendar, const Span& by, bool reject, Int& out) {
  out = ns;
  if (by.date.sign()) {
    DateTime t = wallTime(z, ns);
    if (!addDate(calendar, t.date, by.date, reject, t.date) || !inLimits(t) || !instantOf(z, t, Choice::Compatible, out))
      return false;
  }
  out += by.time;
  return isInstant(out);
}

// --- Texts ---

inline constexpr int kAsNeeded = -1, kNoSeconds = -2;  // instead of a number of digits
struct Precision {
  int digits = kAsNeeded;
  Unit unit = Unit::Nanosecond;
  int64_t step = 1;
};
constexpr Precision precisionOf(Unit smallest, int digits) {
  switch (smallest) {
  case Unit::Minute: return {kNoSeconds, smallest};
  case Unit::Second: return {0, smallest};
  case Unit::Millisecond: return {3, smallest};
  case Unit::Microsecond: return {6, smallest};
  case Unit::Nanosecond: return {9, smallest};
  default: break;
  }
  if (digits <= 0)
    return {digits, digits ? Unit::Nanosecond : Unit::Second};
  Precision out{digits, digits > 6 ? Unit::Nanosecond : digits > 3 ? Unit::Microsecond : Unit::Millisecond};
  for (int i = digits; i % 3; i++)
    out.step *= 10;
  return out;
}

inline void addNumber(std::string& out, int64_t v, size_t width) {
  const std::string text = std::to_string(v);
  out.append(width > text.size() ? width - text.size() : 0, '0') += text;
}
inline void addFraction(std::string& out, int ns, int digits) {
  if (!digits || (digits < 0 && !ns))
    return;
  out += '.';
  const size_t start = out.size();
  addNumber(out, ns, 9);
  if (digits > 0)
    out.resize(start + (size_t)digits);
  while (digits < 0 && out.back() == '0')
    out.pop_back();
}
inline void addTime(std::string& out, const Time& t, int digits) {
  addNumber(out, t.v[0], 2);
  addNumber(out += ':', t.v[1], 2);
  if (digits == kNoSeconds)
    return;
  addNumber(out += ':', t.v[2], 2);
  addFraction(out, t.subSecond(), digits);
}
inline void addYear(std::string& out, int64_t year) {
  if (year < 0 || year > 9999)
    out += year < 0 ? '-' : '+';
  addNumber(out, std::abs(year), year < 0 || year > 9999 ? 6 : 4);
}
inline void addMonthDay(std::string& out, const Date& d) {
  addNumber(out, d.month, 2);
  addNumber(out += '-', d.day, 2);
}
inline void addDate(std::string& out, const Date& d) {
  addYear(out, d.year);
  addMonthDay(out += '-', d);
}
inline void addDateTime(std::string& out, const DateTime& t, int digits) {
  addDate(out, t.date);
  addTime(out += 'T', t.time, digits);
}
inline void addOffset(std::string& out, int64_t ns) {
  const Time t = timeOf(std::abs(ns));
  out += ns < 0 ? '-' : '+';
  addTime(out, t, t.v[2] || t.subSecond() ? kAsNeeded : kNoSeconds);
}
inline void addRoundedOffset(std::string& out, int64_t ns) { addOffset(out, (int64_t)roundTo(ns, kMinute, Rounding::HalfExpand)); }
inline std::string zoneName(const Zone& z) {
  if (z.named)
    return z.named->name;
  std::string out;
  addOffset(out, z.minutes * kMinute);
  return out;
}
enum class Show : uint8_t { Auto, Always, Never, Critical };
inline constexpr const char* kShowNames[] = {"auto", "always", "never", "critical"};
inline void addCalendar(std::string& out, Calendar calendar, Show show) {
  if (show == Show::Never || (show == Show::Auto && calendar == Calendar::Iso))
    return;
  out += show == Show::Critical ? "[!u-ca=" : "[u-ca=";
  (out += intl::calendar_name(calendar)) += ']';
}
inline std::string durationText(const Duration& d, int digits) {
  std::string out = signOf(d) < 0 ? "-P" : "P", time;
  for (int i = 0; i < 6; i++)
    if (const double v = std::fabs(d[i]); v)
      ((i < 4 ? out : time) += std::to_string((int64_t)v)) += "YMWDHM"[i];
  Int ns = 0;
  for (int i = 6; i < 10; i++)
    ns += (Int)std::fabs(d[i]) * kUnitNs[i];
  if (ns || digits != kAsNeeded || largestUnit(d) >= Unit::Second) {
    time += std::to_string((int64_t)(ns / kSecond));
    addFraction(time, (int)(ns % kSecond), digits);
    time += 'S';
  }
  return time.empty() ? out : (out += 'T') += time;
}

// What a text has. Its views are into the text
struct Parsed {
  Date date;
  Time time;
  bool hasYear = false, hasTime = false, utc = false, hasOffset = false, offsetHasSeconds = false;
  int64_t offset = 0;
  std::string_view zone, calendar;
};
enum Goal : unsigned { kZonedDateTime = 1, kDateTime = 2, kInstant = 4, kTime = 8, kMonthDay = 16, kYearMonth = 32, kAnyGoal = 63 };

class TextReader {
public:
  explicit TextReader(std::string_view text) : s(text) {}

  // Reads all of the text as the first goal that fits
  bool read(unsigned goals, Parsed& out) {
    for (unsigned goal = 1; goal <= goals; goal *= 2)
      if (goals & goal)
        if (at = 0, out = {}; readAs((Goal)goal, out) && at == s.size())
          return true;
    return false;
  }
  // An offset up to the minute, or what a name can be
  bool zoneId(Parsed& out) { return at = 0, out = {}, isZoneId(s, out) && at == s.size(); }
  bool offsetOnly(Parsed& out) { return at = 0, out = {}, offset(out) && at == s.size(); }
  bool calendarId() {
    at = 0;
    return annotationValue() && at == s.size();
  }

private:
  std::string_view s;
  size_t at = 0;

  static bool isDigit(char c) { return c >= '0' && c <= '9'; }
  static bool isLower(char c) { return c >= 'a' && c <= 'z'; }
  static bool isAlpha(char c) { return isLower((char)(c | 32)); }
  char peek(size_t ahead = 0) const { return at + ahead < s.size() ? s[at + ahead] : '\0'; }
  bool eat(char c) { return at < s.size() && s[at] == c && ++at; }
  bool eatLetter(char c) { return at < s.size() && (s[at] | 32) == c && isAlpha(s[at]) && ++at; }
  template <class T>
  bool number(int digits, int lo, int hi, T& out) {
    int v = 0;
    if (s.size() - at < (size_t)digits)
      return false;
    for (int i = 0; i < digits; i++) {
      if (!isDigit(s[at + (size_t)i]))
        return false;
      v = v * 10 + (s[at + (size_t)i] - '0');
    }
    if (v < lo || v > hi)
      return false;
    out = v;
    at += (size_t)digits;
    return true;
  }
  // Up to nine digits behind a point or comma, as nanoseconds
  bool fraction(int& ns) {
    at++;
    const size_t start = at;
    for (int place = 100000000; isDigit(peek()); place /= 10, at++) {
      if (at - start == 9)
        return false;
      ns += (peek() - '0') * place;
    }
    return at > start;
  }
  bool atPoint() const { return peek() == '.' || peek() == ','; }

  bool year(Parsed& out) {
    out.hasYear = true;
    if (peek() != '+' && peek() != '-')
      return number(4, 0, 9999, out.date.year);
    const bool negative = peek() == '-';
    at++;
    if (!number(6, negative, 999999, out.date.year))
      return false;
    if (negative)
      out.date.year = -out.date.year;
    return true;
  }
  bool date(Parsed& out) {
    if (!year(out))
      return false;
    const bool dashed = eat('-');
    return number(2, 1, 12, out.date.month) && eat('-') == dashed && number(2, 1, 31, out.date.day) && isValid(out.date);
  }
  // Behind it come seconds of a text with or without colons
  bool clock(int (&v)[3], int lastSecond, bool& hasSeconds, int& sub) {
    if (!number(2, 0, 23, v[0]))
      return false;
    const bool spaced = peek() == ':';
    if (!spaced && !isDigit(peek()))
      return true;
    at += spaced;
    if (!number(2, 0, 59, v[1]))
      return false;
    if (spaced ? !eat(':') : !isDigit(peek()))
      return true;
    hasSeconds = true;
    return number(2, 0, lastSecond, v[2]) && (!atPoint() || fraction(sub));
  }
  bool time(Parsed& out) {
    int v[3] = {}, sub = 0;
    bool seconds = false;
    if (!clock(v, 60, seconds, sub))
      return false;
    out.hasTime = true;
    out.time = {{v[0], v[1], std::min(v[2], 59), sub / 1000000, sub / 1000 % 1000, sub % 1000}};
    return true;
  }
  bool offset(Parsed& out) {
    const bool negative = peek() == '-';
    if (!negative && peek() != '+')
      return false;
    at++;
    int v[3] = {}, sub = 0;
    if (!clock(v, 59, out.offsetHasSeconds, sub))
      return false;
    out.hasOffset = true;
    out.offset = ((v[0] * 60ll + v[1]) * 60 + v[2]) * kSecond + sub;
    if (negative)
      out.offset = -out.offset;
    return true;
  }
  bool anyOffset(Parsed& out, bool z) {
    if (z && eatLetter('z'))
      return out.utc = true;
    return (peek() != '+' && peek() != '-') || offset(out);
  }

  bool isZoneId(std::string_view, Parsed& out) {
    const size_t start = at;
    if (peek() == '+' || peek() == '-') {
      Parsed own;
      if (!offset(own) || own.offsetHasSeconds)
        return false;
      out.offset = own.offset;
      out.hasOffset = true;
    } else {
      do {
        if (!isAlpha(peek()) && peek() != '.' && peek() != '_')
          return false;
        while (isAlpha(peek()) || isDigit(peek()) || (peek() && std::string_view("._-+").find(peek()) != std::string_view::npos))
          at++;
      } while (eat('/'));
    }
    out.zone = s.substr(start, at - start);
    return true;
  }
  bool annotationValue() {
    do {
      const size_t start = at;
      while (isAlpha(peek()) || isDigit(peek()))
        at++;
      if (at == start)
        return false;
    } while (eat('-'));
    return true;
  }
  // The time zone and what else is in brackets
  bool annotations(Parsed& out, bool needsZone) {
    if (const std::string_view first = s.substr(at, s.find(']', at) - at); peek() == '[' && first.find('=') == std::string_view::npos) {
      at++;
      eat('!');
      Parsed zone;
      if (!isZoneId(s, zone) || !eat(']'))
        return false;
      out.zone = zone.zone;
    } else if (needsZone) {
      return false;
    }
    bool critical = false, first = true;
    while (eat('[')) {
      const bool flag = eat('!');
      size_t start = at;
      if (!isLower(peek()) && peek() != '_')
        return false;
      while (isLower(peek()) || isDigit(peek()) || peek() == '_' || peek() == '-')
        at++;
      const std::string_view key = s.substr(start, at - start);
      start = at + 1;
      if (!eat('=') || !annotationValue())
        return false;
      if (key != "u-ca") {
        if (flag)
          return false;
      } else if (first) {
        first = false;
        critical = flag;
        out.calendar = s.substr(start, at - start);
      } else if (flag || critical) {
        return false;
      }
      if (!eat(']'))
        return false;
    }
    return true;
  }
  bool dateTime(Parsed& out, bool zoned, bool needsTime) {
    if (!date(out))
      return false;
    if (peek() == ' ' || peek() == 'T' || peek() == 't') {
      at++;
      if (!time(out) || !anyOffset(out, zoned))
        return false;
    } else if (needsTime) {
      return false;
    }
    return annotations(out, zoned);
  }
  bool yearMonth(Parsed& out) { return year(out) && (eat('-'), number(2, 1, 12, out.date.month)); }
  bool monthDay(Parsed& out) {
    if (peek() == '-' && peek(1) == '-')
      at += 2;
    return number(2, 1, 12, out.date.month) && (eat('-'), number(2, 1, 31, out.date.day)) && out.date.day <= daysInMonth(1972, out.date.month);
  }
  static bool isIso(std::string_view calendar) {
    constexpr std::string_view kIso = "iso8601";
    return calendar.empty() || (calendar.size() == kIso.size() && std::equal(calendar.begin(), calendar.end(), kIso.begin(), [](char a, char b) { return (a | 32) == (b | 32); }));
  }
  bool readAs(Goal goal, Parsed& out) {
    const auto retry = [&](bool needsTime) { return at = 0, out = {}, dateTime(out, false, needsTime); };
    switch (goal) {
    case kZonedDateTime: return dateTime(out, true, false);
    case kDateTime: return dateTime(out, false, false);
    case kInstant:
      if (!date(out) || (peek() != ' ' && peek() != 'T' && peek() != 't'))
        return false;
      at++;
      return time(out) && anyOffset(out, true) && (out.utc || out.hasOffset) && annotations(out, false);
    case kTime: {
      const bool marked = eatLetter('t');
      if (time(out) && anyOffset(out, false)) {
        // Without the letter it must not be a month or a day, too
        Parsed other;
        TextReader a(s.substr(0, at)), b(s.substr(0, at));
        if ((marked || (!(a.yearMonth(other) && a.at == at) && !(b.monthDay(other) && b.at == at))) && annotations(out, false) && at == s.size())
          return true;
      }
      return retry(true);
    }
    case kYearMonth:
      if (yearMonth(out) && annotations(out, false) && at == s.size())
        return isIso(out.calendar);
      return retry(false);
    case kMonthDay:
      if (monthDay(out) && annotations(out, false) && at == s.size())
        return isIso(out.calendar);
      return retry(false);
    default: return false;
    }
  }
};

}  // namespace temporal
