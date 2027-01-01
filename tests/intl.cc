// Tests of lib/intl: its data, and numbers, plural forms, dates and time zones as CLDR wants them
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "intl/calendar.h"
#include "intl/date.h"
#include "intl/duration.h"
#include "intl/names.h"
#include "intl/number.h"
#include "intl/subtags.h"
#include "intl/zone.h"
#include "unicode/text.h"

#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

using namespace intl;

static int failed = 0, checked = 0;
static void same(const char* what, std::string_view is, std::string_view wanted) {
    checked++;
    if (is == wanted) return;
    failed++;
    std::printf("%s: \"%.*s\", not \"%.*s\"\n", what, (int)is.size(), is.data(), (int)wanted.size(), wanted.data());
}
#define CHECK(x) same(#x, (x) ? "true" : "false", "true")

// Out of a place whose memory is used again: a format must not keep views of itself
static NumberFormat made(std::string_view name, NumberOptions o) {
    const Locale locale = best_available(name);
    o.system = default_system(locale);
    alignas(NumberFormat) unsigned char memory[sizeof(NumberFormat)];
    NumberFormat* first = new (memory) NumberFormat(name, locale, o);
    NumberFormat moved(std::move(*first));
    first->~NumberFormat();
    std::memset(memory, '#', sizeof memory);
    return moved;
}
static std::string number(std::string_view name, const NumberOptions& o, double v) {
    Parts out(false);
    made(name, o).format(Decimal(v), out);
    return out.text;
}
static std::string range(std::string_view name, const NumberOptions& o, double from, double to) {
    Parts out(true);
    made(name, o).format_range(Decimal(from), Decimal(to), out);
    CHECK(out.list.empty() || out.list.back().end == out.text.size());
    return out.text;
}

// All blocks are whole, and what the data does not have it has from its parents
template <class A, size_t N> static void area(A& texts, const data::Block (&blocks)[N]) {
    for (size_t i = 0; i + 1 < N; i++) CHECK(texts.sheet(i).count() == blocks[i].count);
}

static void damaged() {
    // Each of the blocks of German with one bit changed, and cut: empty, or whole by chance, but nothing behind its end
    Locale german = kRoot;
    CHECK(find_locale("de", german));
    const size_t language = data::kLocales[german].block;
    const data::Block& block = data::kNumbersBlocks[language];
    const size_t end = data::kNumbersBlocks[language + 1].at;
    std::vector<uint64_t> words(std::begin(data::kNumbersPacked), std::begin(data::kNumbersPacked) + end / 8 + 1);
    CHECK(data::Sheet(words.data(), block, end).count() == block.count);
    size_t refused = 0;
    for (size_t at = block.at; at < end; at++) {
        words[at / 8] ^= uint64_t{1} << (at % 8 * 8 + at % 7);
        const data::Sheet changed(words.data(), block, end);
        refused += changed.count() == 0;
        for (uint16_t key = 0; key < 64; key++) (void)std::string(changed.find(german, key));
        words[at / 8] ^= uint64_t{1} << (at % 8 * 8 + at % 7);
        CHECK(data::Sheet(words.data(), block, at).count() == 0);
    }
    CHECK(refused > (end - block.at) / 2);
    const data::Block wrong[] = {{block.at, block.size - 1, block.count}, {block.at, block.size + 1, block.count}, {block.at, block.size, block.count + 1}, {block.at, block.size, block.count - 1}, {block.at + 1, block.size, block.count}};
    for (const data::Block& b : wrong) CHECK(data::Sheet(words.data(), b, end).count() == 0);

    // An area with damaged blocks for all but the root locale gives its texts
    static data::Block blocks[std::size(data::kNumbersBlocks)];
    for (size_t i = 0; i < std::size(blocks); i++) {
        blocks[i] = data::kNumbersBlocks[i];
        if (i > 0) blocks[i].size++;
    }
    static Area broken(data::kNumbersPacked, blocks);
    const size_t group = data::kNumberOfSystem + static_cast<size_t>(data::NumberItem::Group);
    same("damaged", find(broken, german, group), ",");
    same("whole", find(numbers, german, group), ".");
}

static std::string joined(const Subtags& tag) {
    std::string out = tag.language;
    for (const std::string& part : {tag.script, tag.region})
        if (!part.empty()) out += "-" + part;
    for (const std::string& part : tag.variants) out += "-" + part;
    return out;
}

static void tags() {
    const struct {
        Subtags     tag;
        const char *canonical, *most, *least;
    } kTags[] = {{{"zh", "", "TW", {}}, "zh-TW", "zh-Hant-TW", "zh-TW"},
                 {{"zh", "Hans", "HK", {}}, "zh-Hans-HK", "zh-Hans-HK", "zh-Hans-HK"},
                 {{"zh", "Hans", "CN", {}}, "zh-Hans-CN", "zh-Hans-CN", "zh"},
                 {{"sr", "", "ME", {}}, "sr-ME", "sr-Latn-ME", "sr-ME"},
                 {{"sh", "", "", {}}, "sr-Latn", "sr-Latn-RS", "sr-Latn"},
                 {{"iw", "", "", {}}, "he", "he-Hebr-IL", "he"},
                 {{"und", "Arab", "PK", {}}, "und-Arab-PK", "ur-Arab-PK", "ur"},
                 {{"und", "Latn", "", {}}, "und-Latn", "en-Latn-US", "en"},
                 {{"hy", "", "SU", {}}, "hy-AM", "hy-Armn-AM", "hy"},
                 {{"ru", "", "SU", {}}, "ru-RU", "ru-Cyrl-RU", "ru"},
                 {{"sgn", "", "DE", {}}, "gsg", "gsg", "gsg"},
                 {{"hy", "", "", {"arevmda"}}, "hyw", "hyw-Armn-AM", "hyw"},
                 {{"zh", "", "", {"hakka"}}, "hak", "hak-Hans-CN", "hak"},
                 {{"ja", "Latn", "", {"hepburn", "heploc"}}, "ja-Latn-alalc97", "ja-Latn-JP-alalc97", "ja-Latn-alalc97"},
                 {{"xx", "", "US", {}}, "xx-US", "xx-US", "xx-US"}};
    for (const auto& t : kTags) {
        Subtags tag = t.tag;
        canonicalize(tag);
        same("canonical", joined(tag), t.canonical);
        Subtags most = tag;
        maximize(most);
        same("most likely", joined(most), t.most);
        minimize(tag);
        same("least", joined(tag), t.least);
    }
    same("value", canonical_value("ca", "islamicc"), "islamic-civil");
    same("value, as it is", canonical_value("nu", "latn"), "latn");
}

// The clocks of three zones with the rules of 2027, without any file of the system
static bool clocks(std::string_view zone, int64_t utc, ZoneTime& out) {
    const bool summer = utc >= 1806195600 && utc < 1824944400; // 28 March to 31 October
    if (zone == "Europe/Berlin") out = {summer ? 7200 : 3600, summer};
    else if (zone == "Europe/London" || zone == "Europe/Dublin") out = {summer ? 3600 : 0, summer};
    else if (zone == "Asia/Calcutta" || zone == "Asia/Kolkata") out = {19800, false};
    else if (zone == "Etc/UTC") out = {0, false};
    else return false;
    return true;
}
static std::string zone(std::string_view name, std::string_view zone, char letter, size_t size, bool summer = false) {
    const std::string_view full = name;
    const Locale           locale = best_available(name);
    return ZoneNames(full, locale, default_system(locale), zone).text(summer ? 1814400000 : 1798821845, letter, size, clocks);
}
static Moment moment(int year, int month, int day, int weekday, int hour, int minute) {
    Moment m;
    m.year = year, m.month = month - 1, m.day = day, m.weekday = weekday, m.hour = hour, m.minute = minute;
    return m;
}
static DateFormat date_format(std::string_view name, DateOptions o) {
    const std::string full(name);
    const Locale      locale = best_available(name);
    o.system = default_system(locale);
    return DateFormat(full, locale, o);
}
static std::string date(std::string_view name, const DateOptions& o, const Moment& m = moment(2027, 1, 1, 5, 16, 4)) {
    Parts out(false);
    date_format(name, o).format(m, {}, out);
    return out.text;
}
static std::string date_range(std::string_view name, const DateOptions& o, const Moment& a, const Moment& b) {
    Parts out(true);
    date_format(name, o).format_range(a, {}, b, {}, out);
    CHECK(!out.list.empty() && out.list.back().end == out.text.size());
    return out.text;
}

static void date_tests() {
    using W = DateWidth;
    DateOptions numeric, text, time, both, full;
    numeric.year = numeric.month = numeric.day = W::Numeric;
    text.year = text.day = W::Numeric, text.month = W::Short;
    time.hour = time.minute = W::Numeric;
    both = text, both.hour = both.minute = W::Numeric;
    full.date_style = DateStyle::Full, full.time_style = DateStyle::Short;
    same("date, en", date("en", numeric), "1/1/2027");
    same("date, en-GB", date("en-GB", numeric), "01/01/2027");
    same("date, de", date("de", numeric), "1.1.2027");
    same("date, sv", date("sv", numeric), "2027-01-01");
    same("date, ja", date("ja", text), "2027年1月1日");
    same("date, ar-EG", date("ar-EG", numeric), "١\u200f/١\u200f/٢٠٢٧");
    same("date, es", date("es", text), "1 ene 2027");
    same("date and time, en", date("en", both), "Jan 1, 2027, 4:04\u202fPM");
    same("date and time, de", date("de", both), "1. Jan. 2027, 16:04");
    same("styles, en", date("en", full), "Friday, January 1, 2027 at 4:04\u202fPM");
    same("styles, de", date("de", full), "Freitag, 1. Januar 2027 um 16:04");
    same("styles, fr", date("fr", full), "vendredi 1 janvier 2027 à 16:04");
    time.hour_letter = 'H';
    same("24 hours, en", date("en", time), "16:04");
    time.hour_letter = 'h';
    same("12 hours, de", date("de", time), "4:04\u202fPM");
    time.hour_letter = 0;
    DateOptions minutes = numeric;
    minutes.hour = minutes.minute = W::Numeric;
    same("one word for the hour", date("bg", minutes), "1.01.2027\u202fг., 16:04 ч.");
    DateOptions part;
    part.hour = W::Numeric, part.day_period = W::Long, part.hour_letter = 'h';
    same("part of the day", date("en", part), "4 in the afternoon");
    same("noon", date("en", part, moment(2027, 1, 1, 5, 12, 0)), "12 noon");
    same("midnight", date("en", part, moment(2027, 1, 1, 5, 0, 0)), "12 in the morning");
    DateOptions era;
    era.year = W::Numeric, era.era = W::Short;
    same("before Christ", date("en", era, moment(-43, 3, 15, 5, 0, 0)), "44 BC");

    const Moment a = moment(2027, 1, 1, 5, 9, 0);
    same("range, same", date_range("en", numeric, a, a), "1/1/2027");
    same("range of days, en", date_range("en", text, a, moment(2027, 1, 5, 2, 9, 0)), "Jan 1\u2009–\u20095, 2027");
    same("range of months, en", date_range("en", text, a, moment(2027, 3, 5, 5, 9, 0)), "Jan 1\u2009–\u2009Mar 5, 2027");
    same("range of years, de", date_range("de", text, a, moment(2028, 3, 5, 0, 9, 0)), "1. Jan. 2027\u2009–\u20095. März 2028");
    same("range of minutes, en", date_range("en", time, a, moment(2027, 1, 1, 5, 9, 45)), "9:00\u2009–\u20099:45\u202fAM");
    same("range of times on days", date_range("en", time, a, moment(2027, 1, 5, 2, 9, 0)), "1/1/2027, 9:00\u202fAM\u2009–\u20091/5/2027, 9:00\u202fAM");
    same("range of times with the day", date_range("en", both, a, moment(2027, 1, 1, 5, 17, 30)), "Jan 1, 2027, 9:00\u202fAM\u2009–\u20095:30\u202fPM");

#if LIB_INTL_CALENDARS
    const auto in = [&](std::string_view locale, DateOptions options, std::string_view calendar, Moment m) {
        CHECK(find_calendar(calendar, options.calendar));
        return date(locale, options, m);
    };
    DateOptions long_text, medium;
    long_text.year = long_text.day = W::Numeric, long_text.month = W::Long;
    medium.date_style = DateStyle::Medium;
    same("Buddhist", in("th", numeric, "buddhist", a), "1/1/2570");
    same("Coptic", in("en", long_text, "coptic", a), "Kiahk 23, 1743 AM");
    same("Ethiopic", in("en", long_text, "ethiopic", a), "Tahsas 23, 2019 AM");
    same("Hebrew", in("en", long_text, "hebrew", a), "22 Tevet 5787");
    same("Hebrew, leap year", in("en", long_text, "hebrew", moment(2024, 3, 20, 3, 9, 0)), "10 Adar II 5784");
    same("Hebrew letters", in("he", medium, "hebrew", a), "כ״ב בטבת תשפ״ז");
    same("Indian", in("en", long_text, "indian", a), "Pausa 11, 1948 Śaka");
    same("Islamic", in("en", long_text, "islamic-civil", a), "Rajab 22, 1448 AH");
    same("Umm al-Qura", in("en", long_text, "islamic-umalqura", a), "Rajab 23, 1448 AH");
    same("Japanese", in("ja", long_text, "japanese", a), "令和9年1月1日");
    same("Japanese, first year", in("ja", long_text, "japanese", moment(2019, 6, 13, 4, 9, 0)), "令和元年6月13日");
    same("Japanese, last day of an era", in("ja", long_text, "japanese", moment(2019, 4, 30, 2, 9, 0)), "平成31年4月30日");
    same("Persian", in("fa", long_text, "persian", a), "۱۱ دی ۱۴۰۵");
    same("Republic of China", in("zh-TW", long_text, "roc", a), "民國116年1月1日");
    same("range in two months", [&] {
        DateOptions months;
        months.year = W::Numeric, months.month = W::Long, months.calendar = Calendar::Buddhist;
        return date_range("fa", months, moment(2024, 9, 25, 3, 9, 0), moment(2024, 10, 5, 6, 9, 0));
    }(), "سپتامبر تا اکتبر ۲۵۶۷ تقویم بودایی");
    CHECK(default_calendar("th") == Calendar::Buddhist && default_calendar("fa-AF") == Calendar::Persian && default_calendar("en-US") == Calendar::Gregorian);
#endif
#if LIB_INTL_ZONES
    same("zone, en", zone("en", "Europe/Berlin", 'z', 1), "GMT+1");
    same("zone, de", zone("de", "Europe/Berlin", 'z', 1, true), "MESZ");
    same("zone, long", zone("en", "Europe/Berlin", 'z', 4, true), "Central European Summer Time");
    same("zone, generic", zone("de", "Europe/Berlin", 'v', 4), "Mitteleuropäische Zeit");
    same("zone, winter in London", zone("en", "Europe/London", 'z', 4), "Greenwich Mean Time");
    same("zone, by its other name", zone("en", "Asia/Kolkata", 'z', 4), "India Standard Time");
    same("zone, by CLDR's name", zone("en", "Asia/Calcutta", 'z', 4), "India Standard Time");
    same("zone, universal", zone("en", "Etc/UTC", 'z', 1), "UTC");
#if LIB_INTL_REGIONS
    same("zone, by the region", zone("fr", "Europe/Berlin", 'v', 1), "heure : Allemagne");
#endif
#endif
    same("offset", zone("en", "Asia/Calcutta", 'O', 1), "GMT+5:30");
    same("offset, long", zone("fr", "Europe/Berlin", 'O', 4), LIB_INTL_ZONES ? "UTC+01:00" : "GMT+01:00");
    same("offset, digits", zone("ar-EG", "Europe/Berlin", 'O', 1), LIB_INTL_ZONES ? "غرينتش+١" : "GMT+١");

    each_text(data::kNames, [&](size_t, std::string_view name) {
        for (const DateOptions* o : {&numeric, &text, &time, &both, &full})
            for (const std::string& made : {date(name, *o), date_range(name, *o, a, moment(2027, 1, 1, 5, 9, 45)), date_range(name, *o, a, moment(2027, 3, 5, 5, 9, 0))})
                CHECK(!made.empty() && made.find_first_of("{}'") == made.npos && utf8::is_valid(made.data(), made.size()));
        return false;
    });
#if LIB_INTL_CALENDARS
    each_text(data::kCalendars, [&](size_t i, std::string_view name) {
        DateOptions options = long_text;
        if (!find_calendar(name, options.calendar)) return false;
        each_text(data::kNames, [&](size_t, std::string_view locale) {
            const std::string made = date(locale, options) + date_range(locale, options, a, moment(2028, 3, 5, 5, 9, 0));
            CHECK(made.find_first_of("{}'") == made.npos && utf8::is_valid(made.data(), made.size()));
            return false;
        });
        // Days follow each other: the next is one later, or the first of a month
        CalendarDate last = in_calendar(static_cast<Calendar>(i), 1890, 1, 1);
        for (int year = 1890; year < 2110; ++year)
            for (int month = 1; month <= 12; ++month)
                for (int day = year == 1890 && month == 1 ? 2 : 1; day <= 28; ++day) {
                    const CalendarDate next = in_calendar(static_cast<Calendar>(i), year, month, day);
                    CHECK(day == 1 || next.day == last.day + 1 || (next.day == 1 && last.day >= 5 && last.day <= 31));
                    last = next;
                }
        return false;
    });
#endif
}

static std::string list(std::string_view name, ListType type, Width width, std::initializer_list<std::string_view> items) {
    const Locale locale = best_available(name);
    std::string  out;
    ListFormat(name, locale, type, width)
        .format(items.size(), [&](size_t i) { return items.begin()[i]; }, [&](size_t i) { out += items.begin()[i]; }, [&](std::string_view t) { out += t; });
    return out;
}
static std::string relative(std::string_view name, double value, std::string_view unit, Width width = Width::Long, bool words = false) {
    const Locale locale = best_available(name);
    Parts        out(false);
    RelativeFormat(name, locale, width, words, default_system(locale)).format(value, find_relative_unit(unit), out);
    return out.text;
}
static std::string named(std::string_view name, NameType type, std::string_view code, Width width = Width::Long, bool dialects = true) {
    return DisplayNames(best_available(name), type, width, dialects).of(code);
}
static void phrase_tests() {
    same("list of none", list("en", ListType::And, Width::Long, {}), "");
    same("list of one", list("en", ListType::And, Width::Long, {"a"}), "a");
    same("list of two", list("en", ListType::And, Width::Long, {"a", "b"}), "a and b");
    same("list, en", list("en", ListType::And, Width::Long, {"a", "b", "c", "d"}), "a, b, c, and d");
    same("list, de", list("de", ListType::Or, Width::Long, {"a", "b", "c"}), "a, b oder c");
    same("list, before the sound of i", list("es", ListType::And, Width::Long, {"padre", "hijo"}), "padre e hijo");
    same("list, before hie", list("es", ListType::And, Width::Long, {"agua", "hielo"}), "agua y hielo");
    same("list, before the sound of o", list("es", ListType::Or, Width::Long, {"7", "8"}), "7 u 8");
    same("list, he", list("he", ListType::And, Width::Long, {"א", "b"}), "א ו-b");
    same("relative, en", relative("en", -1, "day"), "1 day ago");
    same("relative in a word", relative("en", -1, "days", Width::Long, true), "yesterday");
    same("relative without a word", relative("en", -1.5, "day", Width::Long, true), "1.5 days ago");
    same("relative, negative zero", relative("de", -0.0, "day"), "vor 0 Tagen");
    same("relative, ru", relative("ru", 3, "hour"), "через 3 часа");
    same("relative, ar", relative("ar", 2, "day"), "خلال يومين");
    same("relative, short", relative("en", 2, "month", Width::Short), "in 2 mo.");
    CHECK(find_relative_unit("dayss") == kNone && find_relative_unit("da") == kNone);
    same("name of a field", named("en", NameType::DateTimeField, "weekOfYear", Width::Short), "wk.");
#if LIB_INTL_LANGUAGES
    same("name with a dialect", named("en", NameType::Language, "en-US"), "American English");
    same("short name with a dialect", named("en", NameType::Language, "en-US", Width::Short), "US English");
    same("name of a script", named("de", NameType::Script, "Latn"), "Lateinisch");
    same("name of a calendar", named("fr", NameType::Calendar, "gregory"), "calendrier grégorien");
    same("no name", named("en", NameType::Language, "xx"), "");
#if LIB_INTL_REGIONS
    same("name without a dialect", named("en", NameType::Language, "en-US", Width::Long, false), "English (United States)");
    same("name with all parts", named("en", NameType::Language, "sr-Latn-RS"), "Serbian (Latin, Serbia)");
    same("parentheses in others", named("de", NameType::Language, "az-Arab-IQ"), "Aserbaidschanisch (Arabisch, Irak)");
#endif
#endif
#if LIB_INTL_REGIONS
    same("name of a region", named("ja", NameType::Region, "DE"), "ドイツ");
    same("short name of a region", named("en", NameType::Region, "GB", Width::Short), "UK");
#endif
#if LIB_INTL_CURRENCIES
    same("name of a currency", named("es", NameType::Currency, "EUR"), "euro");
#endif

    using Style = DurationOptions::Style;
    const auto duration = [](std::string_view name, const DurationOptions& o, const Duration& d) {
        Parts out(false);
        DurationFormat(name, best_available(name), o, Width::Short).format(d, out);
        return out.text;
    };
    DurationOptions clock;
    for (size_t i = 4; i < kDurationUnits; ++i) clock.units[i] = {i == 4 ? Style::Numeric : i < 7 ? Style::TwoDigit : Style::Fractional, i < 7};
    same("duration as a clock", duration("en", clock, {0, 0, 0, 0, 1, 5, 7, 89, 0, 0}), "1:05:07.089");
    same("duration below zero", duration("en", clock, {0, 0, 0, 0, 0, -5, -7, 0, 0, 0}), "-0:05:07");
    same("duration of many parts of a second", duration("en", clock, {0, 0, 0, 0, 0, 0, 1, 2500, 0, 9007199254740992}), "0:00:9007202.754740992");
#if LIB_INTL_UNITS
    same("duration, en", duration("en", {}, {0, 0, 0, 2, 1, 5, 0, 0, 0, 0}), "2 days, 1 hr, 5 min");
    same("duration, de", duration("de", {}, {0, 0, 0, 0, 1, 0, 1, 0, 0, 0}), "1 Std., 1 Sek.");
#endif
    Duration read;
    CHECK(parse_duration("-P1Y2M3W4DT5H6M7.008009010S", read) && read == (Duration{-1, -2, -3, -4, -5, -6, -7, -8, -9, -10}));
    CHECK(parse_duration("PT1.5H", read) && read == (Duration{0, 0, 0, 0, 1, 30, 0, 0, 0, 0}));
    for (const char* wrong : {"", "P", "PT", "P1", "P1H", "P1DT", "P1M1Y", "PT1.5H2M", "P1.5D", "PT1.S", "P4294967296Y", "x"}) CHECK(!parse_duration(wrong, read));
    CHECK(!is_valid({1, -1}) && is_valid({1, 1}));
    each_text(data::kNames, [&](size_t, std::string_view name) {
        std::string made = list(name, ListType::Or, Width::Short, {"a", "b", "c", "d"}) + relative(name, 5, "week") + relative(name, -2, "day", Width::Narrow, true) +
                           named(name, NameType::Language, "sr-Latn-RS") + duration(name, {}, {1, 2, 3, 4, 5, 6, 7, 8, 9, 10});
        CHECK(made.find_first_of("{}'") == made.npos && utf8::is_valid(made.data(), made.size()));
        return false;
    });
}

int main() {
    CHECK(data::subtags.sheet(0).count() == data::kSubtagsBlocks[0].count);
    tags();
    area(numbers, data::kNumbersBlocks);
#if LIB_INTL_CURRENCIES
    area(currencies, data::kCurrenciesBlocks);
#endif
#if LIB_INTL_UNITS
    area(units, data::kUnitsBlocks);
#endif
    area(dates, data::kDatesBlocks);
#if LIB_INTL_CALENDARS
    area(calendars, data::kCalendarsBlocks);
#endif
#if LIB_INTL_REGIONS
    area(regions, data::kRegionsBlocks);
#endif
#if LIB_INTL_ZONES
    area(zones, data::kZonesBlocks);
#endif
    area(phrases, data::kPhrasesBlocks);
#if LIB_INTL_LANGUAGES
    area(languages, data::kLanguagesBlocks);
#endif
    damaged();
    phrase_tests();

    // Names of locales
    const struct {
        const char *name, *found;
    } kNames[] = {{"de", "de"}, {"de-XX", "de"}, {"zh-TW", "zh-TW"}, {"zh-Hant-XX", "zh-Hant"}, {"sr-RS", "sr-RS"}, {"xx", ""}, {"de-u-co-phonebk", "de"}, {"", ""}};
    for (const auto& n : kNames) {
        std::string_view name = n.name;
        best_available(name);
        same(n.name, name, n.found);
    }

    NumberOptions o;
    same("en", number("en", o, 1234567.891), "1,234,567.891");
    same("de", number("de", o, -1234567.891), "-1.234.567,891");
    same("hi", number("hi", o, 1234567.891), "12,34,567.891");
    same("es, four digits", number("es", o, 1234), "1234");
    same("es, five digits", number("es", o, 12345), "12.345");
    same("fr", number("fr", o, 1234.5), "1\u202f234,5");
    same("ar-EG", number("ar-EG", o, 1234.5), "١٬٢٣٤٫٥");
    same("nan", number("en", o, std::nan("")), "NaN");
    o.style = Style::Percent;
    o.max_fraction = 0;
    same("percent, de", number("de", o, 0.256), "26\u00a0%");

    o = {};
    o.style = Style::Currency;
    o.currency = "EUR";
    o.min_fraction = o.max_fraction = 2;
    same("euro, en", number("en", o, -1234.5), "-€1,234.50");
    same("euro, de", number("de", o, 1234.5), "1.234,50\u00a0€");
    same("range, en", range("en", o, 3, 5), "€3.00 – €5.00");
    same("range, de", range("de", o, 3, 5), "3,00–5,00\u00a0€");
    same("range of one", range("en", o, 3, 3), "~€3.00");
    NumberOptions powers;
    powers.notation = Notation::Scientific;
    same("range with exponents, he", range("he", powers, -5, -3), "\u200e-5E0 – 3E0");
    // Direction marks are literals, and literals in a row are one
    NumberOptions marked;
    marked.notation = Notation::Compact;
    marked.style = Style::Currency;
    marked.currency = "EUR";
    Parts parts(true);
    made("he", marked).format(Decimal(-12000.0), parts);
    std::string shown;
    size_t at = 0;
    for (const Parts::Entry& e : parts.list) {
        if (e.part != Part::Literal) shown += std::string(kPartNames[static_cast<size_t>(e.part)]) + "=" + parts.text.substr(at, e.end - at) + " ";
        else shown += "_ ";
        at = e.end;
    }
    same("parts of a text with marks", shown, "_ minusSign=- _ integer=12 compact=K _ currency=€ ");
    o.accounting = true;
    same("accounting", number("en", o, -3), "(€3.00)");
    o.accounting = false;
    o.currency_display = CurrencyDisplay::Code;
    same("code", number("en", o, 3), "EUR\u00a03.00");
#if LIB_INTL_CURRENCIES
    o.currency_display = CurrencyDisplay::Name;
    same("name", number("en", o, 1), "1.00 euros");
    o.min_fraction = o.max_fraction = 0;
    same("name of one", number("en", o, 1), "1 euro");
    same("name, pl", number("pl", o, 5), "5 euro");
#endif

    o = {};
    o.notation = Notation::Compact;
    o.grouping = Grouping::Min2;
    o.type = Digits::Type::More;
    o.max_fraction = 0;
    o.max_significant = 2;
    same("compact, en", number("en", o, 1234), "1.2K");
    same("compact, rounded up", number("en", o, 999999), "1M");
    same("compact, en-IN", number("en-IN", o, 1234567), "12L");
    same("compact, ja", number("ja", o, 12345678), "1235万");
    same("compact, more than the last", number("en", o, 1e16), "10,000T");
    o.compact_width = Width::Long;
    same("compact, long", number("en", o, 1234), "1.2 thousand");
    same("compact, es", number("es", o, 1e6), "1 millón");
    same("compact, es, more", number("es", o, 2e6), "2 millones");

#if LIB_INTL_UNITS
    o = {};
    o.style = Style::Unit;
    o.unit = find_unit("kilometer-per-hour");
    same("unit", number("en", o, 50), "50 km/h");
    o.unit = find_unit("liter-per-day");
    o.unit_width = Width::Long;
    same("unit of two", number("en", o, 2), "2 liters per day");
    o.unit = find_unit("day");
    same("a word for two", number("he", o, 2), "יומיים");
    same("range with a word for two", range("he", o, 1, 2), "1–2 ימים");
    o.unit = find_unit("liter-per-day");
    same("a word for one, divided", number("ar", o, 1), "لتر في اليوم");
    CHECK(!find_unit("foo") && !find_unit("meter-per-foo") && !find_unit("kilometer-per-hour-per-hour"));
#endif

    // Rounding
    const double kValues[] = {2.5, -2.5, 1.5, 0.4, -0.4, 2.51};
    const char* const kRounded[] = {"3 -2 2 1 -0 3", "2 -3 1 0 -1 2", "3 -3 2 1 -1 3", "2 -2 1 0 -0 2", "3 -2 2 0 -0 3", "2 -3 1 0 -0 3", "3 -3 2 0 -0 3", "2 -2 1 0 -0 3", "2 -2 2 0 -0 3"};
    o = {};
    o.max_fraction = 0;
    for (size_t m = 0; m < std::size(kRounded); m++) {
        o.mode = static_cast<Rounding>(m);
        std::string all;
        for (const double v : kValues) all += (all.empty() ? "" : " ") + number("en", o, v);
        same(kRoundingNames[m], all, kRounded[m]);
    }
    o = {};
    o.min_fraction = o.max_fraction = 2;
    o.increment = 25;
    same("increment", number("en", o, 1.37), "1.25");
    same("increment, half", number("en", o, 1.375), "1.50");
    same("increment, carry", number("en", o, 99.9), "100.00");
    Parts big(false);
    made("en", {}).format(Decimal("12345678901234567890.125", false), big);
    same("many digits", big.text, "12,345,678,901,234,567,890.125");

    // Plural forms
    const auto form = [](std::string_view name, const char* integer, const char* fraction, size_t exponent = 0) {
        return kPluralNames[static_cast<size_t>(plural(cardinal_rules(name), Operands(integer, fraction, exponent)))];
    };
    same("plural, en 1", form("en", "1", ""), "one");
    same("plural, en 1.0", form("en", "1", "0"), "other");
    same("plural, ru 22", form("ru", "22", ""), "few");
    same("plural, ru 25", form("ru", "25", ""), "many");
    same("plural, ar 0", form("ar", "0", ""), "zero");
    same("plural, fr 1.5", form("fr", "1", "5"), "one");
    same("plural, fr 1.5 million", form("fr", "1", "5", 6), "many");
    same("plural, pt-PT 0", form("pt-PT", "0", ""), "other");
    same("plural, pt 0", form("pt", "0", ""), "one");
    same("no rule for ordinals", kPluralNames[static_cast<size_t>(made("de", {}).plural_of(Decimal(1.0), ordinal_rules("de")))], "other");
    same("ordinal, en 22", kPluralNames[static_cast<size_t>(plural(ordinal_rules("en-US"), Operands("22", "")))], "two");
    same("plural of a range, de", kPluralNames[static_cast<size_t>(plural_range("de-AT", Plural::Other, Plural::One))], "one");

    // Every locale can write all kinds
    each_text(data::kNames, [](size_t, std::string_view name) {
        for (const Style style : {Style::Decimal, Style::Percent, Style::Currency, Style::Unit})
            for (const Notation notation : {Notation::Standard, Notation::Scientific, Notation::Compact}) {
                NumberOptions all;
                all.style = style;
                all.notation = notation;
                all.currency = "USD";
                all.unit = find_unit("day");
                const std::string text = number(name, all, 1234567);
                CHECK(!text.empty() && text.find("{") == text.npos && utf8::is_valid(text.data(), text.size()));
            }
        return false;
    });
    date_tests();
    std::printf("intl: %d checks, %d failed\n", checked, failed);
    return failed != 0;
}
