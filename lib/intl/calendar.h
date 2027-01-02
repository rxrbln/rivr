// Dates in the calendars that CLDR knows, from days
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_CALENDAR_H
#define LIB_INTL_CALENDAR_H

#include "locale.h"
#include "places.h"
#include "data/calendars.h"

#include <algorithm>
#include <array>
#include <numeric>

namespace intl {

#if LIB_INTL_CALENDARS
inline Area calendars(data::kCalendarsPacked, data::kCalendarsBlocks);
#endif

enum class Calendar : uint8_t { // in the order of data::kCalendars
    Gregorian, Generic, Buddhist, Coptic, EthiopicAmeteAlem, Ethiopic, Hebrew, Indian, IslamicCivil, IslamicTabular, UmmAlQura, Iso, Japanese, Persian, Roc, Chinese, Dangi
};

struct CalendarDate {
    int64_t year = 1970;
    int     era = 1, month = 0, day = 1; // the era and the month as places in the texts of the calendar
    int     month_number = 1;
    bool    leap = false; // a month between two with a number

    int year_of_cycle() const { return static_cast<int>(((year - 4) % 60 + 60) % 60); } // in those of 60 years, from 0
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

// The new year is the day of the new moon, moved so that it and the holidays of the year do not fall on certain days of the week
constexpr bool    hebrew_leap(int64_t year) { return 7 * year + 1 - floor_div(7 * year + 1, 19) * 19 < 7; }
constexpr int64_t hebrew_year_start(int64_t year) {
    constexpr int64_t kHour = 1080, kDay = 24 * kHour; // in parts of a day
    const int64_t     months = floor_div(235 * year - 234, 19), parts = months * (12 * kHour + 793) + 11 * kHour + 204;
    const int64_t     day = months * 29 + floor_div(parts, kDay), time = parts - floor_div(parts, kDay) * kDay, weekday = day - floor_div(day, 7) * 7;
    if (weekday == 2 || weekday == 4 || weekday == 6) return day + 1;
    if (weekday == 1 && time >= 15 * kHour + 204 && !hebrew_leap(year)) return day + 2;
    return day + (weekday == 0 && time >= 21 * kHour + 589 && hebrew_leap(year - 1));
}

// `year` counts from the first day of the year 1
constexpr int64_t islamic_year_start(int64_t year) { return (year - 1) * 354 + floor_div(3 + 11 * year, 30); }
// Those of the table, by the sum of their days
constexpr int64_t kUmalquraFirst = 1300;
constexpr auto    umalqura_starts() {
    std::array<int32_t, std::size(kUmalqura) + 1> out{};
    out[0] = static_cast<int32_t>(islamic_year_start(kUmalquraFirst));
    for (size_t i = 0; i < std::size(kUmalqura); ++i) {
        out[i + 1] = out[i] + 348;
        for (unsigned months = kUmalqura[i]; months; months &= months - 1) ++out[i + 1];
    }
    return out;
}
inline constexpr auto kUmalquraStarts = umalqura_starts();

// Outside of the table months and years of the mean length: month 0 began 7.08 days after 1970
constexpr int64_t lunar_month_start(int64_t month) { return floor_div(month * 29530588853 + 7080000000, 1000000000); }
constexpr int64_t lunar_month_at(int64_t day) { return floor_div(day * 1000000000 + 999999999 - 7080000000, 29530588853); }
constexpr int64_t kLunarFirst = 1900, kLunarLast = kLunarFirst + static_cast<int64_t>(std::size(kLunar[0])) - 1;
// The first month is the one that a longitude of the sun of 330 degrees is in
constexpr int64_t lunar_term(int64_t year, int64_t n) { return floor_div(5930400 + (12 * (year - 1970) + n) * 3652422, 120000); }

inline bool persian_common(int64_t year) { return std::binary_search(std::begin(kPersianCommon), std::end(kPersianCommon), year); }

} // namespace data

// A year of a calendar, as Temporal counts them: without eras, the one before 1 is 0
struct CalendarYear {
    int64_t                 start = 0; // days since 1970
    int                     months = 12;
    int                     leap_month = 0; // its place from 1; 0 if the year has none
    std::array<uint8_t, 13> sizes{};

    int days() const { return std::accumulate(sizes.begin(), sizes.begin() + months, 0); }
};

// The years that differ from those of the Gregorian calendar only by their number: that of their year 1, less 1
constexpr bool has_gregorian_months(Calendar calendar) {
    return calendar == Calendar::Gregorian || calendar == Calendar::Generic || calendar == Calendar::Iso || calendar == Calendar::Japanese || calendar == Calendar::Buddhist ||
           calendar == Calendar::Roc;
}
constexpr int gregorian_offset(Calendar calendar) { return calendar == Calendar::Buddhist ? -543 : calendar == Calendar::Roc ? 1911 : 0; }

constexpr bool is_lunar(Calendar calendar) { return calendar == Calendar::Chinese || calendar == Calendar::Dangi; }
// The year in the table, or 0
constexpr uint32_t lunar_year(Calendar calendar, int64_t year) {
    return year >= data::kLunarFirst && year <= data::kLunarLast ? data::kLunar[calendar == Calendar::Dangi][year - data::kLunarFirst] : 0;
}

inline int64_t calendar_year_start(Calendar calendar, int64_t year) {
    using data::floor_div, data::civil_days, data::leap;
    constexpr int64_t kFirst = data::kJulianDayOf1970;
    switch (calendar) {
    case Calendar::Coptic: return 1824665 - kFirst + 365 * year + floor_div(year, 4);
    case Calendar::EthiopicAmeteAlem: year -= 5500; [[fallthrough]];
    case Calendar::Ethiopic: return 1723856 - kFirst + 365 * year + floor_div(year, 4);
    case Calendar::Hebrew: return 347998 - kFirst + data::hebrew_year_start(year);
    case Calendar::Indian: return civil_days(year + 78, 3, leap(year + 78) ? 21 : 22);
    case Calendar::IslamicTabular: return 1948439 - kFirst + data::islamic_year_start(year);
    case Calendar::UmmAlQura:
        if (year >= data::kUmalquraFirst && year < data::kUmalquraFirst + static_cast<int64_t>(data::kUmalquraStarts.size()))
            return 1948440 - kFirst + data::kUmalquraStarts[static_cast<size_t>(year - data::kUmalquraFirst)];
        [[fallthrough]];
    case Calendar::IslamicCivil: return 1948440 - kFirst + data::islamic_year_start(year);
    case Calendar::Chinese:
    case Calendar::Dangi:
        if (const uint32_t known = lunar_year(calendar, year)) return civil_days(year, 1, 1) + (known >> 17);
        if (const uint32_t last = lunar_year(calendar, year - 1)) { // the one behind the table
            int64_t start = civil_days(year - 1, 1, 1) + (last >> 17) + (last >> 13 & 15 ? 377 : 348);
            for (uint32_t long_ones = last & 0x1fff; long_ones; long_ones &= long_ones - 1) ++start;
            return start;
        }
        return data::lunar_month_start(data::lunar_month_at(data::lunar_term(year, 0)));
    case Calendar::Persian: return 1948320 - kFirst + 365 * (year - 1) + floor_div(8 * year + 21, 33) - data::persian_common(year - 1);
    default: return civil_days(year + gregorian_offset(calendar), 1, 1);
    }
}

inline CalendarYear calendar_year(Calendar calendar, int64_t year) {
    CalendarYear out;
    out.start = calendar_year_start(calendar, year);
    const int  days = static_cast<int>(calendar_year_start(calendar, year + 1) - out.start);
    const auto sizes = [&](auto&& size) {
        for (int i = 0; i < out.months; ++i) out.sizes[i] = static_cast<uint8_t>(size(i));
    };
    switch (calendar) {
    case Calendar::Coptic:
    case Calendar::EthiopicAmeteAlem:
    case Calendar::Ethiopic:
        out.months = 13;
        sizes([&](int i) { return i < 12 ? 30 : days - 360; });
        break;
    case Calendar::Hebrew: {
        if (days > 360) out.months = 13, out.leap_month = 6;
        const int common = days % 10; // 3, 4 or 5
        sizes([&](int i) {
            if (out.leap_month && i >= 5 && --i == 4) return 30;
            return i == 1 ? 29 + (common == 5) : i == 2 ? 30 - (common == 3) : 30 - i % 2;
        });
        break;
    }
    case Calendar::Indian: sizes([&](int i) { return i == 0 ? days - 335 : i < 6 ? 31 : 30; }); break;
    case Calendar::IslamicTabular:
    case Calendar::IslamicCivil:
    case Calendar::UmmAlQura:
        if (const int64_t at = year - data::kUmalquraFirst; calendar == Calendar::UmmAlQura && at >= 0 && at < static_cast<int64_t>(std::size(data::kUmalqura)))
            sizes([&](int i) { return 29 + (data::kUmalqura[at] >> (11 - i) & 1); });
        else
            sizes([&](int i) { return i < 11 ? 30 - i % 2 : days - 325; });
        break;
    case Calendar::Chinese:
    case Calendar::Dangi: {
        out.months = days > 360 ? 13 : 12;
        if (const uint32_t known = lunar_year(calendar, year)) {
            out.leap_month = known >> 13 & 15;
            sizes([&](int i) { return 29 + (known >> i & 1); });
            break;
        }
        const int64_t first = data::lunar_month_at(out.start + 14);
        int64_t       begin = out.start;
        sizes([&](int i) {
            const int64_t from = begin;
            begin = i + 1 == out.months ? out.start + days : data::lunar_month_start(first + i + 1);
            return begin - from;
        });
        // The one that the sun does not reach a multiple of 30 degrees in
        for (int i = 1; out.months == 13 && !out.leap_month; ++i)
            if (i == 12 || data::lunar_month_at(data::lunar_term(year, i)) > first + i) out.leap_month = i + 1;
        break;
    }
    case Calendar::Persian: sizes([&](int i) { return i < 6 ? 31 : i < 11 ? 30 : days - 336; }); break;
    default: sizes([&](int i) { return i == 1 ? days - 337 : 30 + ((i + 1 + (i > 6)) & 1); });
    }
    return out;
}

// Where years and months are of a length that changes, the sum of the months before a year
inline int64_t calendar_months_before(Calendar calendar, int64_t year) {
    if (is_lunar(calendar)) return data::lunar_month_at(calendar_year_start(calendar, year) + 14);
    return calendar == Calendar::Hebrew                                                                                            ? data::floor_div(235 * year - 234, 19)
           : calendar == Calendar::Coptic || calendar == Calendar::Ethiopic || calendar == Calendar::EthiopicAmeteAlem ? 13 * year
                                                                                                                       : 12 * year;
}
// The year that a month counted in that way is in
inline int64_t calendar_year_of_month(Calendar calendar, int64_t month) {
    int64_t year = data::floor_div(month, calendar_months_before(calendar, 1) - calendar_months_before(calendar, 0) > 12 ? 13 : 12);
    if (calendar == Calendar::Hebrew || is_lunar(calendar)) year = data::floor_div(month * 19, 235) + (is_lunar(calendar) ? 1968 : -1);
    while (calendar_months_before(calendar, year) > month) --year;
    while (calendar_months_before(calendar, year + 1) <= month) ++year;
    return year;
}

// A day of a calendar. The months count from 1, `number` and `leap` tell those apart that have a name of their own
struct CalendarDay {
    int64_t year = 1970;
    int     month = 1, day = 1, number = 1;
    bool    leap = false;
};
inline void name_month(const CalendarYear& year, CalendarDay& day) {
    day.leap = day.month == year.leap_month;
    day.number = day.month - (year.leap_month && day.month >= year.leap_month);
}
// The place of a month with a name; 0 if the year does not have it
inline int find_month(const CalendarYear& year, int number, bool leap) {
    const int common = number + (year.leap_month && number >= year.leap_month);
    return leap ? (year.leap_month && number + 1 == year.leap_month ? year.leap_month : 0) : number >= 1 && common <= year.months ? common : 0;
}

// Whether some years have a leap month behind the common one with that number
constexpr bool has_leap_month(Calendar calendar, int number) {
    return is_lunar(calendar) || (calendar == Calendar::Hebrew && number == 5);
}
// A year with more days than others, or with more months
inline bool is_leap_year(Calendar calendar, const CalendarYear& year) {
    if (calendar == Calendar::Hebrew || is_lunar(calendar)) return year.leap_month;
    return year.days() > (calendar == Calendar::IslamicCivil || calendar == Calendar::IslamicTabular || calendar == Calendar::UmmAlQura ? 354 : 365);
}

// `days` since 1970; `in` has its year then
inline CalendarDay calendar_day(Calendar calendar, int64_t days, CalendarYear& in) {
    struct Mean {
        int64_t years, days;
    };
    const Mean  mean = has_gregorian_months(calendar) || calendar == Calendar::Indian || is_lunar(calendar)                  ? Mean{400, 146097}
                       : calendar == Calendar::Hebrew                                                                         ? Mean{98496, 35975351}
                       : calendar == Calendar::Persian                                                                        ? Mean{33, 12053}
                       : calendar == Calendar::Coptic || calendar == Calendar::Ethiopic || calendar == Calendar::EthiopicAmeteAlem ? Mean{4, 1461}
                                                                                                                              : Mean{30, 10631};
    CalendarDay out;
    out.year = data::floor_div((days - calendar_year_start(calendar, 1)) * mean.years, mean.days) + 1;
    while (calendar_year_start(calendar, out.year) > days) --out.year;
    while (calendar_year_start(calendar, out.year + 1) <= days) ++out.year;
    in = calendar_year(calendar, out.year);
    int64_t rest = days - in.start;
    for (; rest >= in.sizes[out.month - 1]; ++out.month) rest -= in.sizes[out.month - 1];
    out.day = static_cast<int>(rest) + 1;
    name_month(in, out);
    return out;
}
inline int64_t days_of(const CalendarYear& year, int month, int day) {
    return std::accumulate(year.sizes.begin(), year.sizes.begin() + month - 1, year.start) + day - 1;
}

struct JapaneseEra {
    const char* name;
    int         year, month, day;
};
inline constexpr JapaneseEra kJapaneseEras[] = {{"meiji", 1868, 10, 23}, {"taisho", 1912, 7, 30}, {"showa", 1926, 12, 25}, {"heisei", 1989, 1, 8}, {"reiwa", 2019, 5, 1}};
// Its place from 1; 0 before the first one
constexpr size_t japanese_era(int64_t days) {
    size_t era = std::size(kJapaneseEras);
    while (era > 0 && days < data::civil_days(kJapaneseEras[era - 1].year, kJapaneseEras[era - 1].month, kJapaneseEras[era - 1].day)) --era;
    return era;
}

// The eras by their names in Temporal (tc39.es/proposal-intl-era-monthcode, table 2); `first` is the year of a calendar that
// is 1 in the era, `back` says that they are counted back from there
struct CalendarEra {
    Calendar    calendar;
    const char *name, *alias;
    int         first = 1;
    bool        back = false;
};
inline constexpr CalendarEra kCalendarEras[] = {
    {Calendar::Buddhist, "be", ""},
    {Calendar::Coptic, "am", ""},
    {Calendar::EthiopicAmeteAlem, "aa", ""},
    {Calendar::Ethiopic, "am", ""},
    {Calendar::Ethiopic, "aa", "", -5499},
    {Calendar::Gregorian, "ce", "ad"},
    {Calendar::Gregorian, "bce", "bc", 0, true},
    {Calendar::Hebrew, "am", ""},
    {Calendar::Indian, "shaka", ""},
    {Calendar::IslamicCivil, "ah", ""},
    {Calendar::IslamicCivil, "bh", "", 0, true},
    {Calendar::IslamicTabular, "ah", ""},
    {Calendar::IslamicTabular, "bh", "", 0, true},
    {Calendar::UmmAlQura, "ah", ""},
    {Calendar::UmmAlQura, "bh", "", 0, true},
    {Calendar::Japanese, "ce", "ad"},
    {Calendar::Japanese, "bce", "bc", 0, true},
    {Calendar::Persian, "ap", ""},
    {Calendar::Roc, "roc", ""},
    {Calendar::Roc, "broc", "", 0, true},
};
inline bool has_eras(Calendar calendar) {
    return std::any_of(std::begin(kCalendarEras), std::end(kCalendarEras), [&](const CalendarEra& e) { return e.calendar == calendar; });
}
// The year of the calendar for one of an era; false if it does not have the era
inline bool year_of_era(Calendar calendar, std::string_view era, int64_t of_era, int64_t& out) {
    for (const CalendarEra& e : kCalendarEras)
        if (e.calendar == calendar && !era.empty() && (era == e.name || era == e.alias)) {
            out = e.back ? e.first + 1 - of_era : e.first - 1 + of_era;
            return true;
        }
    for (const JapaneseEra& e : kJapaneseEras)
        if (calendar == Calendar::Japanese && era == e.name) {
            out = e.year - 1 + of_era;
            return true;
        }
    return false;
}
// The era of a day in a year of the calendar, null if it has none, and the number that the year has in it
inline const char* era_of(Calendar calendar, int64_t days, int64_t year, int64_t& of_era) {
    // Japan took over the Gregorian calendar in the sixth year of Meiji
    if (calendar == Calendar::Japanese && year >= 1873) {
        const JapaneseEra& e = kJapaneseEras[japanese_era(days) - 1];
        of_era = year - e.year + 1;
        return e.name;
    }
    const CalendarEra* found = nullptr;
    for (const CalendarEra& e : kCalendarEras)
        if (e.calendar == calendar && (!found || year < 1)) found = &e; // the second one is that before the first
    if (!found) return nullptr;
    of_era = found->back ? found->first + 1 - year : year - found->first + 1;
    return found->name;
}

// A date of the proleptic Gregorian calendar, its month from 1, in another one
inline CalendarDate in_calendar(Calendar calendar, int64_t year, int month, int day) {
    CalendarDate  out;
    const int64_t days = data::civil_days(year, month, day);
    if (has_gregorian_months(calendar)) {
        out.year = year - gregorian_offset(calendar);
        out.month = month - 1;
        out.day = day;
        out.month_number = month;
    } else {
        CalendarYear      in;
        const CalendarDay at = calendar_day(calendar, days, in);
        out.year = at.year;
        out.month_number = at.month;
        out.month = at.month - 1;
        out.day = at.day;
        if (is_lunar(calendar)) {
            out.month_number = at.number;
            out.month = at.number - 1;
            out.leap = at.leap;
        }
        if (calendar == Calendar::Hebrew) // its texts have the first Adar before the common one, and another name for that in a leap year at the end
            out.month = at.leap ? 5 : at.number < 6 ? at.number - 1 : at.number == 6 && in.leap_month ? 13 : at.number;
    }
    // The years of the second era, counted back before its year 1
    const auto two_eras = [&] {
        out.era = out.year > 0;
        if (out.year <= 0) out.year = 1 - out.year;
    };
    switch (calendar) {
    case Calendar::Ethiopic:
        out.era = out.year > 0;
        if (out.year <= 0) out.year += 5500;
        break;
    case Calendar::Japanese: {
        const size_t era = japanese_era(days);
        if (era == 0) {
            two_eras();
        } else {
            out.year -= kJapaneseEras[era - 1].year - 1;
            out.era = static_cast<int>(era) + 1;
        }
        break;
    }
    case Calendar::Generic:
    case Calendar::Gregorian:
    case Calendar::Iso:
    case Calendar::Roc: two_eras(); break;
    case Calendar::Coptic: out.era = 1; break; // CLDR has a place for one before it
    case Calendar::IslamicCivil:
    case Calendar::IslamicTabular:
    case Calendar::UmmAlQura:
        two_eras();
        out.era = !out.era; // CLDR has the one before the other behind it
        break;
    default: out.era = 0;
    }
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
    if (!LIB_INTL_CALENDARS) return Calendar::Gregorian;
    return static_cast<Calendar>(Place(tag_of(name)).calendars()[0] - 'a');
}

} // namespace intl

#endif
