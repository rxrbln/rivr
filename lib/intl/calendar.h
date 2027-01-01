// Dates in the calendars that CLDR knows, from days
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_CALENDAR_H
#define LIB_INTL_CALENDAR_H

#include "locale.h"
#include "subtags.h"
#include "data/calendars.h"

#include <algorithm>
#include <bitset>

namespace intl {

#if LIB_INTL_CALENDARS
inline Area calendars(data::kCalendarsPacked, data::kCalendarsBlocks);
#endif

enum class Calendar : uint8_t { // in the order of data::kCalendars
    Gregorian, Generic, Buddhist, Coptic, EthiopicAmeteAlem, Ethiopic, Hebrew, Indian, IslamicCivil, IslamicTabular, UmmAlQura, Iso, Japanese, Persian, Roc
};

struct CalendarDate {
    int64_t year = 1970;
    int     era = 1, month = 0, day = 1; // the era and the month as places in the texts of the calendar
    int     month_number = 1;
};

namespace data {

constexpr int64_t floor_div(int64_t a, int64_t b) { return a / b - (a % b < 0); }

// Days since 1970 in the proleptic Gregorian calendar
constexpr int64_t civil_days(int64_t year, int month, int day) {
    year -= month <= 2;
    const int64_t era = floor_div(year, 400), of_era = year - era * 400;
    return era * 146097 + of_era * 365 + of_era / 4 - of_era / 100 + (153 * (month + (month > 2 ? -3 : 9)) + 2) / 5 + day - 1 - 719468;
}
constexpr bool leap(int64_t year) { return year % 4 == 0 && (year % 100 != 0 || year % 400 == 0); }

inline constexpr int64_t kJulianDayOf1970 = 2440588;

// Twelve months of 30 days and five or six days; `epoch` is the Julian day before its year 0
inline CalendarDate coptic(int64_t julian, int64_t epoch) {
    CalendarDate  out;
    const int64_t cycle = floor_div(julian - epoch, 1461), rest = julian - epoch - cycle * 1461, year = rest == 1460 ? 3 : rest / 365;
    const int     day = static_cast<int>(rest == 1460 ? 365 : rest % 365);
    out.year = 4 * cycle + year;
    out.month = day / 30;
    out.day = day % 30 + 1;
    return out;
}

// The new year is the day of the new moon, moved so that it and the holidays of the year do not fall on certain days of the week
inline int64_t hebrew_year_start(int64_t year) {
    constexpr int64_t kHour = 1080, kDay = 24 * kHour; // in parts of a day
    const auto        leap_year = [](int64_t y) { return 7 * y + 1 - floor_div(7 * y + 1, 19) * 19 < 7; };
    const int64_t     months = floor_div(235 * year - 234, 19), parts = months * (12 * kHour + 793) + 11 * kHour + 204;
    const int64_t     day = months * 29 + floor_div(parts, kDay), time = parts - floor_div(parts, kDay) * kDay, weekday = day - floor_div(day, 7) * 7;
    if (weekday == 2 || weekday == 4 || weekday == 6) return day + 1;
    if (weekday == 1 && time >= 15 * kHour + 204 && !leap_year(year)) return day + 2;
    return day + (weekday == 0 && time >= 21 * kHour + 589 && leap_year(year - 1));
}
inline CalendarDate hebrew(int64_t julian) {
    const int64_t days = julian - 347998;
    CalendarDate  out;
    out.year = floor_div(days * 98496, 35975351) + 2;
    while (hebrew_year_start(out.year) > days) --out.year;
    const int64_t length = hebrew_year_start(out.year + 1) - hebrew_year_start(out.year);
    const bool    leap_year = length > 360;
    int64_t       rest = days - hebrew_year_start(out.year);
    out.month = 0;
    for (;; ++out.month, ++out.month_number) {
        if (out.month == 5 && !leap_year) ++out.month; // the first Adar
        const int size = out.month == 1 ? 29 + (length % 10 == 5) : out.month == 2 ? 30 - (length % 10 == 3) : out.month < 6 ? 30 - (out.month == 3) : 29 + out.month % 2;
        if (rest < size) break;
        rest -= size;
    }
    if (out.month == 6 && leap_year) out.month = 13; // the second Adar has a name of its own
    out.day = static_cast<int>(rest) + 1;
    out.era = 0;
    return out;
}

// `days` since the first one of the year 1
inline CalendarDate islamic(int64_t days) {
    CalendarDate out;
    const auto   start = [](int64_t year) { return (year - 1) * 354 + floor_div(3 + 11 * year, 30); };
    out.year = floor_div(30 * days + 10646, 10631);
    const int64_t of_year = days - start(out.year);
    out.month = static_cast<int>(std::min<int64_t>(of_year * 2 / 59, 11));
    out.day = static_cast<int>(of_year - (29 * out.month + (out.month + 1) / 2)) + 1;
    return out;
}
inline CalendarDate umm_al_qura(int64_t days) {
    constexpr int64_t kStart = 460322; // of 1300
    int64_t           rest = days - kStart;
    CalendarDate      out;
    if (rest >= 0)
        for (out.year = 1300; out.year < 1300 + static_cast<int64_t>(std::size(kUmalqura)); ++out.year) {
            const unsigned long months = kUmalqura[out.year - 1300];
            const int64_t       size = 348 + static_cast<int64_t>(std::bitset<12>(months).count());
            if (rest >= size) {
                rest -= size;
                continue;
            }
            for (out.month = 0;; ++out.month) {
                const int month = 29 + static_cast<int>(months >> (11 - out.month) & 1u);
                if (rest < month) break;
                rest -= month;
            }
            out.day = static_cast<int>(rest) + 1;
            return out;
        }
    return islamic(days);
}

inline CalendarDate persian(int64_t julian) {
    constexpr int64_t kEpoch = 1948320;
    const int64_t     days = julian - kEpoch;
    const auto        common = [](int64_t year) { return std::binary_search(std::begin(kPersianCommon), std::end(kPersianCommon), year); };
    CalendarDate      out;
    out.year = floor_div(33 * days + 3, 12053) + 1;
    int64_t of_year = days - (365 * (out.year - 1) + floor_div(8 * out.year + 21, 33) - common(out.year - 1));
    if (of_year < 0) {
        --out.year;
        of_year += 365 + 1;
    }
    if (of_year == 365 && common(out.year)) ++out.year, of_year = 0;
    out.month = static_cast<int>(of_year < 216 ? of_year / 31 : (of_year - 6) / 30);
    out.day = static_cast<int>(of_year - (out.month < 7 ? 31 * out.month : 30 * out.month + 6)) + 1;
    return out;
}

inline CalendarDate indian(int64_t year, int month, int day) {
    CalendarDate  out;
    const int64_t days = civil_days(year, month, day);
    out.year = year - 78;
    int64_t of_year = days - civil_days(year, 3, leap(year) ? 21 : 22);
    bool    longer = leap(year);
    if (of_year < 0) {
        longer = leap(year - 1);
        of_year = days - civil_days(year - 1, 3, longer ? 21 : 22);
        --out.year;
    }
    for (out.month = 0;; ++out.month) {
        const int size = out.month == 0 ? 30 + longer : out.month < 6 ? 31 : 30;
        if (of_year < size) break;
        of_year -= size;
    }
    out.day = static_cast<int>(of_year) + 1;
    return out;
}

} // namespace data

// A date of the proleptic Gregorian calendar, its month from 1, in another one
inline CalendarDate in_calendar(Calendar calendar, int64_t year, int month, int day) {
    CalendarDate  out;
    const int64_t days = data::civil_days(year, month, day), julian = days + data::kJulianDayOf1970;
    out.year = year;
    out.month = month - 1;
    out.day = day;
    // The years of the second era, counted back before its year 1
    const auto two_eras = [&](int before, int after) {
        out.era = out.year > 0 ? after : before;
        if (out.year <= 0) out.year = 1 - out.year;
    };
    switch (calendar) {
    case Calendar::Generic:
    case Calendar::Gregorian:
    case Calendar::Iso: two_eras(0, 1); break;
    case Calendar::Buddhist:
        out.year += 543;
        out.era = 0;
        break;
    case Calendar::Roc:
        out.year -= 1911;
        two_eras(0, 1);
        break;
    case Calendar::Japanese: {
        static constexpr struct { int year, month, day; } kEras[] = {{1868, 10, 23}, {1912, 7, 30}, {1926, 12, 25}, {1989, 1, 8}, {2019, 5, 1}};
        size_t era = std::size(kEras);
        while (era > 0 && days < data::civil_days(kEras[era - 1].year, kEras[era - 1].month, kEras[era - 1].day)) --era;
        if (era == 0) {
            two_eras(0, 1);
        } else {
            out.year -= kEras[era - 1].year - 1;
            out.era = static_cast<int>(era) + 1;
        }
        break;
    }
    case Calendar::Coptic:
        out = data::coptic(julian, 1824665);
        two_eras(0, 1);
        break;
    case Calendar::Ethiopic:
        out = data::coptic(julian, 1723856);
        out.era = out.year > 0;
        if (out.year <= 0) out.year += 5500;
        break;
    case Calendar::EthiopicAmeteAlem:
        out = data::coptic(julian, 1723856);
        out.year += 5500;
        out.era = 0;
        break;
    case Calendar::Hebrew: return data::hebrew(julian);
    case Calendar::Indian:
        out = data::indian(year, month, day);
        out.era = 0;
        break;
    case Calendar::IslamicCivil:
    case Calendar::IslamicTabular:
    case Calendar::UmmAlQura: {
        const int64_t since = julian - (calendar == Calendar::IslamicTabular ? 1948439 : 1948440);
        out = calendar == Calendar::UmmAlQura ? data::umm_al_qura(since) : data::islamic(since);
        out.era = 0;
        break;
    }
    case Calendar::Persian:
        out = data::persian(julian);
        out.era = 0;
        break;
    }
    out.month_number = out.month + 1;
    return out;
}

inline std::string_view calendar_name(Calendar calendar) {
    std::string_view out;
    each_text(data::kCalendars, [&](size_t i, std::string_view name) { return i == static_cast<size_t>(calendar) && (out = name, true); });
    return out;
}
// The calendar with a name of BCP 47; false if it is not known
inline bool find_calendar(std::string_view name, Calendar& out) {
    return each_text(data::kCalendars, [&](size_t i, std::string_view known) {
        if (known != name || i == static_cast<size_t>(Calendar::Generic) || (!LIB_INTL_CALENDARS && i > 0)) return false;
        out = static_cast<Calendar>(i);
        return true;
    });
}
// The one that the region of a locale uses
inline Calendar default_calendar(std::string_view name) {
    Subtags  tag = tag_of(name);
    Calendar out = Calendar::Gregorian;
    if (!LIB_INTL_CALENDARS) return out;
    if (tag.region.empty()) maximize(tag);
    each_text(data::kCalendarOfRegion, [&](size_t, std::string_view known) {
        if (known.substr(0, known.size() - 1) != tag.region) return false;
        out = static_cast<Calendar>(known.back() - 'a');
        return true;
    });
    return out;
}

} // namespace intl

#endif
