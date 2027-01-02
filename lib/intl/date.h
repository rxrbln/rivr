// Dates and times as the locales write them (UTS #35, part 4; ECMA-402, clause 11)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_DATE_H
#define LIB_INTL_DATE_H

#include "number.h"
#include "pattern.h"
#include "places.h"

#include <algorithm>
#include <functional>
#include <tuple>

namespace intl {

enum class DateWidth : uint8_t { None, Numeric, TwoDigit, Long, Short, Narrow };
enum class DateStyle : uint8_t { Full, Long, Medium, Short, None };
enum class ZoneWidth : uint8_t { None, Short, Long, ShortOffset, LongOffset, ShortGeneric, LongGeneric };
inline constexpr const char* kDateWidthNames[] = {"", "numeric", "2-digit", "long", "short", "narrow"};
inline constexpr const char* kDateStyleNames[] = {"full", "long", "medium", "short"};
inline constexpr const char* kZoneWidthNames[] = {"", "short", "long", "shortOffset", "longOffset", "shortGeneric", "longGeneric"};

// What is wanted of a date and time, or what a pattern gives
struct DateFields {
    DateWidth weekday = DateWidth::None, era = DateWidth::None, year = DateWidth::None, month = DateWidth::None, day = DateWidth::None;
    DateWidth day_period = DateWidth::None, hour = DateWidth::None, minute = DateWidth::None, second = DateWidth::None;
    int       fraction = 0; // digits
    ZoneWidth zone = ZoneWidth::None;

    auto all() const { return std::tie(weekday, era, year, month, day, day_period, hour, minute, second, fraction, zone); }
    bool has_date() const { return weekday != DateWidth::None || year != DateWidth::None || month != DateWidth::None || day != DateWidth::None; }
    bool has_time() const {
        return day_period != DateWidth::None || hour != DateWidth::None || minute != DateWidth::None || second != DateWidth::None || fraction;
    }
};
struct DateOptions : DateFields {
    DateStyle date_style = DateStyle::None, time_style = DateStyle::None;
    char      hour_letter = 0; // h, H, K or k; 0 is that of the locale
    size_t    system = 0;      // in data::kSystems
    Calendar  calendar = Calendar::Gregorian;

    friend bool operator==(const DateOptions& a, const DateOptions& b) {
        return a.all() == b.all() && std::tie(a.date_style, a.time_style, a.hour_letter, a.system, a.calendar) ==
                                       std::tie(b.date_style, b.time_style, b.hour_letter, b.system, b.calendar);
    }
};

// A point in time as the clock and the Gregorian calendar of the time zone show it
struct Moment {
    int64_t year = 1970; // 0 is 1 BC
    int     month = 0, day = 1, weekday = 4, hour = 0, minute = 0, second = 0, millisecond = 0;
};

// The hour that the clock of a locale has: h is 1 to 12, H is 0 to 23, K is 0 to 11
inline char default_hour(std::string_view name) { return Place(tag_of(name)).hours()[0]; }

// Which part of the day a minute of it is, 0 to 9 in the order of data::kDayPeriods; -1 if the language has none
inline int day_period(std::string_view name, int minute) {
    for (; !name.empty(); name = name.substr(0, name.rfind('-') == name.npos ? 0 : name.rfind('-')))
        for (const auto& of : data::kDayPeriods) {
            if (!data::listed(of.languages, name)) continue;
            int              found = -1;
            std::string_view rules = of.rules;
            while (!rules.empty()) {
                const int which = rules[0] - 'a';
                int       from = 0, to = 0;
                size_t    at = 1;
                for (; at < rules.size() && rules[at] != '-'; ++at) from = from * 10 + (rules[at] - '0');
                for (++at; at < rules.size() && rules[at] != ';'; ++at) to = to * 10 + (rules[at] - '0');
                rules = rules.substr(at < rules.size() ? at + 1 : at);
                if (from == to && from == minute) return which; // noon and midnight
                if (from < to ? minute >= from && minute < to : from > to && (minute >= from || minute < to)) found = which;
            }
            return found;
        }
    return -1;
}

class DateFormat {
public:
    // Writes the time zone for z, O or v, and their number
    using ZoneText = std::function<std::string(char letter, size_t size)>;

    DateFormat() = default;
    DateFormat(std::string_view name, Locale locale, const DateOptions& options) : _name(name), _options(options) {
        using Item = data::DateItem;
        _texts.locale = locale;
        _texts.calendar = options.calendar;
        _named_first_year = options.calendar == Calendar::Japanese && name.substr(0, name.find('-')) == "ja";
        _digits = data::kSystems[options.system].digits;
        _digit_size = std::string_view(_digits).size() / 10;
        const char usual = default_hour(name);
        _hour = options.hour_letter ? options.hour_letter : usual;
        if (options.date_style != DateStyle::None || options.time_style != DateStyle::None) {
            const auto of = [&](Item first, DateStyle style) { return _texts.at(static_cast<size_t>(first) + static_cast<size_t>(style)); };
            std::string date, time;
            if (options.date_style != DateStyle::None) {
                const std::string_view text = of(Item::FullDate, options.date_style);
                date = data::one_of(text, 0);
                const std::string_view numbers = data::one_of(text, 1);
                _written = numbers == "hebr" ? Written::Hebrew : numbers == "d=hanidays" ? Written::ChineseDays : numbers == "M=romanlow" ? Written::RomanMonths : Written::Digits;
                if (numbers == "hanidec")
                    for (const data::System& system : data::kSystems)
                        if (system.name == numbers) _digits = system.digits, _digit_size = std::string_view(_digits).size() / 10;
            }
            if (options.time_style != DateStyle::None) {
                time = data::one_of(of(Item::FullTime, options.time_style), 0);
                const Skeleton had(time);
                const char     hour = had[Field::Hour].letter;
                if ((hour == 'h' || hour == 'K') != (_hour == 'h' || _hour == 'K')) {
                    std::string wanted = had.text();
                    for (char& c : wanted)
                        if (c == hour) c = _hour;
                    wanted.erase(std::remove(wanted.begin(), wanted.end(), 'a'), wanted.end());
                    time = Patterns(_texts, usual).best(wanted);
                }
                time = with_hour(time);
            }
            _pattern = date.empty() ? time : time.empty() ? date : Patterns::filled(of(Item::JoinFull, options.date_style), {time, date});
            return;
        }
        _pattern = with_hour(patterns_of(usual).best(skeleton(options, _hour)));
    }

    const std::string& name() const { return _name; }
    const std::string& pattern() const { return _pattern; }
    const DateOptions& options() const { return _options; }
    char               hour_letter() const { return _hour; }

    static std::string skeleton(const DateFields& f, char hour) {
        std::string out;
        const auto  add = [&](DateWidth w, char letter, size_t numeric, size_t text) {
            static constexpr size_t kMore[] = {0, 1, 2, 1, 0, 2}; // four letters are long, one more is narrow
            if (w == DateWidth::None) return;
            const size_t i = static_cast<size_t>(w);
            out.append(w == DateWidth::Numeric || w == DateWidth::TwoDigit ? numeric * kMore[i] : w == DateWidth::Short ? text : 3 + kMore[i], letter);
        };
        add(f.weekday, 'E', 1, 3);
        add(f.era, 'G', 1, 3);
        add(f.year, 'y', 1, 1);
        add(f.month, 'M', 1, 3);
        add(f.day, 'd', 1, 1);
        if (f.hour != DateWidth::None) {
            if (hour == 'h' || hour == 'K') add(f.day_period, 'B', 1, 1);
            out.append(f.hour == DateWidth::TwoDigit ? 2 : 1, hour);
        } else {
            add(f.day_period, 'B', 1, 1);
        }
        add(f.minute, 'm', 1, 1);
        add(f.second, 's', 1, 1);
        out.append(static_cast<size_t>(f.fraction), 'S');
        static constexpr const char* kZones[] = {"", "z", "zzzz", "O", "OOOO", "v", "vvvv"};
        return out + kZones[static_cast<size_t>(f.zone)];
    }

    // What the pattern has, as resolvedOptions() gives it
    DateFields fields() const {
        DateFields out;
        each_token(_pattern, [&](std::string_view run, bool letters) {
            const data::Letter* l = letters ? data::letter_of(run[0], run.size()) : nullptr;
            if (!l) return;
            const size_t    n = run.size();
            const DateWidth number = n == 2 ? DateWidth::TwoDigit : DateWidth::Numeric;
            const DateWidth text = n == 4 ? DateWidth::Long : n == 5 ? DateWidth::Narrow : DateWidth::Short;
            switch (l->field) {
            case Field::Era: out.era = text; break;
            case Field::Year: out.year = number; break;
            case Field::Month: out.month = n > 2 ? text : number; break;
            case Field::Weekday: out.weekday = text; break;
            case Field::Day: out.day = number; break;
            case Field::DayPeriod:
                if (run[0] == 'B') out.day_period = text;
                break;
            case Field::Hour: out.hour = number; break;
            case Field::Minute: out.minute = number; break;
            case Field::Second: out.second = number; break;
            case Field::Fraction: out.fraction = static_cast<int>(n); break;
            case Field::Zone:
                out.zone = run[0] == 'z' ? (n == 4 ? ZoneWidth::Long : ZoneWidth::Short)
                         : run[0] == 'O' ? (n == 4 ? ZoneWidth::LongOffset : ZoneWidth::ShortOffset)
                                         : (n == 4 ? ZoneWidth::LongGeneric : ZoneWidth::ShortGeneric);
                break;
            default: break;
            }
        });
        return out;
    }

    void format(const Moment& m, const ZoneText& zone, Parts& out) const { format(_pattern, shown(m), zone, out); }

    // From a to b, each part of it marked with the end it belongs to. What both have in common is written once
    void format_range(const Moment& first_one, const ZoneText& zone_a, const Moment& second_one, const ZoneText& zone_b, Parts& out) const {
        Shown     a = shown(first_one), b = shown(second_one);
        const int differ = a.largest_difference(b);
        Parts     made(true);
        if (differ < 0 || ignored(_pattern, kDiffer[differ].level)) {
            format(_pattern, a, zone_a, out);
            return;
        }
        a.written = b.written = Written::Digits; // as in ICU
        const Range range = range_of(static_cast<size_t>(differ));
        const auto  both = [&](std::string_view first, std::string_view second, Parts& to) {
            format(first, a, zone_a, to);
            format(second, b, zone_b, to);
        };
        const auto fallback = [&](std::string_view pattern, Parts& to) {
            std::string_view joined = _texts.at(data::DateItem::IntervalFallback);
            if (joined.empty()) joined = "{0} \u2013 {1}";
            joined_parts(joined, to, [&](size_t i) { i ? format(pattern, b, zone_b, to) : format(pattern, a, zone_a, to); });
        };
        if (!range.first.empty()) {
            both(range.first, range.second, made);
        } else if (!range.date.empty()) {
            joined_parts(range.glue, made, [&](size_t i) { i ? format(range.date, a, zone_a, made) : fallback(range.time, made); });
        } else {
            fallback(range.second, made);
        }
        // What appears twice and all between it belongs to its end
        size_t span[2][2] = {{made.list.size(), 0}, {made.list.size(), 0}};
        for (size_t i = 0; i < made.list.size(); ++i)
            for (size_t j = i + 1; made.list[i].part != Part::Literal && j < made.list.size(); ++j)
                if (made.list[i].part == made.list[j].part) {
                    const size_t at[] = {i, j};
                    for (size_t k = 0; k < 2; ++k) span[k][0] = std::min(span[k][0], at[k]), span[k][1] = std::max(span[k][1], at[k] + 1);
                    break;
                }
        for (size_t i = 0, from = 0; i < made.list.size(); from = made.list[i++].end) {
            out.source = i >= span[0][0] && i < span[0][1] ? Source::Start : i >= span[1][0] && i < span[1][1] ? Source::End : Source::Shared;
            out.add(made.list[i].part, std::string_view(made.text).substr(from, made.list[i].end - from));
        }
        out.source = Source::Shared;
    }

private:
    enum class Written : uint8_t { Digits, Hebrew, ChineseDays, RomanMonths }; // what some styles have in place of digits

    std::string _name;
    DateOptions _options;
    DateTexts   _texts;
    std::string _pattern;
    const char* _digits = "";
    size_t      _digit_size = 1;
    char        _hour = 'H';
    Written     _written = Written::Digits;
    bool        _named_first_year = false; // of an era

    struct Shown : Moment {
        CalendarDate date;
        Written      written = Written::Digits;

        // 0 to 8 for era, year, month, day, half of the day, hour, minute, second, millisecond; -1 if they are the same
        int largest_difference(const Shown& o) const {
            const bool differ[] = {date.era != o.date.era, date.year != o.date.year, date.month != o.date.month || date.leap != o.date.leap, date.day != o.date.day, hour / 12 != o.hour / 12,
                                   hour != o.hour, minute != o.minute, second != o.second, millisecond != o.millisecond};
            for (size_t i = 0; i < std::size(differ); ++i)
                if (differ[i]) return static_cast<int>(i);
            return -1;
        }
    };
    Shown shown(const Moment& m) const { return {m, in_calendar(_options.calendar, m.year, m.month + 1, m.day), _written}; }

    // The fields that two points in time can differ in, with the letters that CLDR has for them
    static constexpr struct {
        char letters[3];
        int  level;
    } kDiffer[] = {{"G", 0}, {"y", 10}, {"M", 20}, {"d", 30}, {"aB", 40}, {"hH", 50}, {"m", 60}, {"s", 70}, {"S", 80}};
    static constexpr size_t kDay = 3, kHalfDay = 4, kHour = 5, kMinute = 6;
    static constexpr int    level_of(char c) {
        for (const auto& d : kDiffer)
            if (d.letters[0] == c || (c && d.letters[1] == c)) return d.level;
        return c == 'E' || c == 'c' || c == 'e' ? 30 : c == 'L' || c == 'Q' ? 20 : c == 'K' || c == 'k' ? 50 : c == 'b' ? 40 : -1;
    }
    static bool ignored(std::string_view pattern, int level) { // nothing in the pattern is as small as that
        bool out = true;
        each_token(pattern, [&](std::string_view run, bool letters) { out = out && !(letters && level_of(run[0]) >= level); });
        return out;
    }

    // Either a pattern for each end, or (first is empty) one for both in `second`, or a date with a range of times
    struct Range {
        std::string first, second, glue, date, time;
    };
    std::string_view interval(std::string_view skeleton, size_t differ) const {
        std::string_view found;
        each_text(data::kIntervals, [&](size_t i, std::string_view known) {
            const size_t slash = known.size() - 2;
            const char   c = known[slash + 1];
            if (known.substr(0, slash) != skeleton || (c != kDiffer[differ].letters[0] && c != kDiffer[differ].letters[1])) return false;
            const std::string_view text = _texts.at(data::kDateOfInterval + i);
            if (!text.empty() && (found.empty() || c == kDiffer[differ].letters[0])) found = text;
            return false;
        });
        return found;
    }
    enum class Near : uint8_t { Same, Widths, Letters, No }; // how the best skeleton differs from the wanted one
    std::string_view best_interval(std::string wanted, Near& near) const {
        bool changed = false;
        for (const auto& [from, to] : {std::pair{'z', 'v'}, {'k', 'H'}, {'K', 'h'}})
            if (wanted.find(from) != wanted.npos) changed = true, std::replace(wanted.begin(), wanted.end(), from, to);
        if (const size_t size = wanted.size(); wanted.erase(std::remove(wanted.begin(), wanted.end(), 'a'), wanted.end()), wanted.size() != size) changed = true;
        const auto count = [](std::string_view text, char c) { return static_cast<int>(std::count(text.begin(), text.end(), c)); };
        std::string_view best, last;
        int              least = 0x7fffffff;
        near = Near::No;
        each_text(data::kIntervals, [&](size_t i, std::string_view known) {
            known = known.substr(0, known.size() - 2);
            if (known == last || _texts.at(data::kDateOfInterval + i).empty()) return false;
            last = known;
            int  distance = 0;
            bool fields = true;
            for (const char* c = "GyMLEcedBhHmvQwWDsSY"; *c; ++c) {
                const int a = count(wanted, *c), b = count(known, *c);
                if (a == b) continue;
                if (!a || !b) fields = false, distance += 0x1000;
                else distance += *c == 'M' && (a <= 2) != (b <= 2) ? 0x100 : std::abs(a - b);
            }
            if (distance < least) {
                least = distance;
                best = known;
                near = !fields ? Near::No : distance ? Near::Widths : Near::Same;
            }
            return distance == 0;
        });
        if (changed && near != Near::No) near = Near::Letters;
        return best;
    }
    // The pattern with its fields as long as they are wanted
    static std::string widened(std::string_view pattern, std::string_view wanted, std::string_view best, Near near) {
        if (near == Near::Same) return std::string(pattern);
        std::string out;
        each_token(pattern, [&](std::string_view run, bool letters) {
            if (letters) {
                char         c = run[0];
                const char   field = c == 'L' ? 'M' : c;
                const size_t is = static_cast<size_t>(std::count(best.begin(), best.end(), field)) + (c == 'a'),
                             should = static_cast<size_t>(std::count(wanted.begin(), wanted.end(), field));
                if (near == Near::Letters && c == 'v' && wanted.find('z') != wanted.npos) c = 'z';
                out.append(is == run.size() && should > is ? should : run.size(), c);
            } else {
                out += run;
            }
        });
        return out;
    }
    // Where the second time of a pattern for an interval begins: at the first letter that was there before
    void split(const std::string& pattern, Range& to) const {
        std::string seen;
        size_t      at = 0, cut = pattern.size();
        each_token(pattern, [&](std::string_view run, bool letters) {
            if (letters && cut == pattern.size()) {
                // L is the month as M is, c the day of the week as E
                const char field = run[0] == 'L' ? 'M' : run[0] == 'c' ? 'E' : run[0];
                if (seen.find(field) != seen.npos) cut = at;
                seen += field;
            }
            at += run.size();
        });
        to.first = with_hour(std::string_view(pattern).substr(0, cut));
        to.second = with_hour(std::string_view(pattern).substr(cut));
    }

    Range range_of(size_t differ) const {
        Range          out;
        const Skeleton has(_pattern);
        if (is_lunar(_options.calendar) && has.has(Field::Year)) { // CLDR has no intervals for the year that they are written with
            out.second = _pattern;
            return out;
        }
        std::string    date, time, plain_date, plain_time; // plain: as short as the skeletons of intervals
        for (size_t i = 0; i < kFields; ++i) {
            const Skeleton::Of& f = has.fields[i];
            const Field         field = static_cast<Field>(i);
            if (!f.type || f.letter == 'O') continue;
            const bool is_date = field < Field::DayPeriod;
            (is_date ? date : time).append(f.size, f.letter);
            const bool shorter = (field == Field::Month && f.size < 3) || (field == Field::Weekday && f.letter == 'E' && f.size < 4) || field == Field::Day ||
                                 field == Field::Hour || field == Field::Minute || field == Field::Zone;
            (is_date ? plain_date : plain_time).append(shorter ? 1 : f.size, f.letter);
        }
        Patterns               patterns = patterns_of(default_hour(_name));
        const auto             pattern_of = [&](const std::string& skeleton) { return with_hour(patterns.best(skeleton)); };
        out.second = pattern_of(has.text());
        const std::string&     wanted = time.empty() ? plain_date : plain_time;
        Near                   near = Near::No;
        const std::string_view best = best_interval(wanted, near);
        if (!time.empty() && date.empty() && differ <= kDay) {
            out.second = pattern_of((differ ? "yMd" : "GyMd") + time);
            return out;
        }
        if (time.empty()) {
            if (near == Near::No) return out;
            std::string skeleton = wanted, nearest(best);
            for (size_t f = kDay;; --f) {
                std::string_view found = interval(nearest, f);
                std::string      from = nearest;
                Near             how = near;
                if (found.empty() && ignored(nearest, kDiffer[f].level)) {
                    if (f == differ) return out;
                    if (f == 0) break;
                    continue;
                }
                bool extended = false;
                if (found.empty()) {
                    extended = true;
                    const std::string longer = kDiffer[f].letters[0] + nearest;
                    found = interval(longer, f);
                    if (found.empty() && near == Near::Same) {
                        const std::string_view other = best_interval(longer, how);
                        if (how != Near::No) found = interval(other, f), from = other;
                    }
                }
                if (f == differ) {
                    if (!found.empty()) split(widened(found, skeleton, from, how), out);
                    return out;
                }
                if (extended && !found.empty() && f < kDay) {
                    skeleton.insert(0, 1, kDiffer[f].letters[0]);
                    nearest.insert(0, 1, kDiffer[f].letters[0]);
                }
                if (f == 0) break;
            }
            return out;
        }
        const std::string_view glue = _texts.at(data::DateItem::JoinPlain);
        if (near == Near::No) {
            if (differ > kDay && !date.empty()) out.glue = glue, out.date = pattern_of(plain_date), out.time = pattern_of(plain_time);
            return out;
        }
        if (differ <= kDay) {
            // All of both, with the fields that are not shown but differ
            std::string skeleton = has.text();
            bool        shown = true;
            for (size_t f = kDay;; --f) {
                shown = date.find(kDiffer[f].letters[0]) != date.npos;
                if (!shown) skeleton.insert(0, 1, kDiffer[f].letters[0]);
                if (f == differ) break;
            }
            if (!shown) out.second = pattern_of(skeleton);
            return out;
        }
        std::string_view found = interval(best, differ);
        if (found.empty() && differ == kHalfDay) found = interval(best, kHour);
        if (found.empty()) {
            if (!date.empty()) out.glue = glue, out.date = pattern_of(plain_date), out.time = pattern_of(plain_time);
            return out;
        }
        const std::string times = widened(found, wanted, best, near);
        split(date.empty() ? times : Patterns::filled(glue, {times, pattern_of(date)}), out);
        return out;
    }
    // Calls each(i) where {i} is in a pattern, and adds the text between
    template <class Each> static void joined_parts(std::string_view pattern, Parts& out, Each&& each) {
        for (;;) {
            const size_t at = pattern.find('{');
            std::string  text(pattern.substr(0, at));
            text.erase(std::remove(text.begin(), text.end(), '\''), text.end());
            out.add(Part::Literal, text);
            if (at == pattern.npos || at + 2 >= pattern.size()) return;
            each(static_cast<size_t>(pattern[at + 1] - '0'));
            pattern = pattern.substr(at + 3);
        }
    }

    // With the decimal sign of the numbers for parts of a second
    Patterns patterns_of(char usual) const {
        Patterns out(_texts, usual);
        for (const size_t system : {_options.system, size_t{0}})
            if (const std::string_view sign = find(numbers, _texts.locale, data::kNumberOfSystem + system * data::kNumberItems + static_cast<size_t>(data::NumberItem::Decimal));
                system < data::kSystemsWithData && sign.data()) {
                out.set_decimal(sign);
                break;
            }
        return out;
    }
    std::string with_hour(std::string_view pattern) const {
        std::string out;
        each_token(pattern, [&](std::string_view run, bool letters) {
            const bool hour = letters && (run[0] == 'h' || run[0] == 'H' || run[0] == 'K' || run[0] == 'k');
            if (hour) out.append(run.size(), _hour);
            else out += run;
        });
        return out;
    }

    std::string digits(int64_t n, size_t least) const {
        std::string ascii = std::to_string(n), text;
        if (ascii.size() < least) ascii.insert(0, least - ascii.size(), '0');
        for (const char c : ascii)
            if (c == '-') text += c;
            else text.append(_digits + static_cast<size_t>(c - '0') * _digit_size, _digit_size);
        return text;
    }
    void number(Parts& out, Part part, int64_t n, size_t least) const { out.add(part, digits(n, least)); }
    // The name from the list of its width: wide, abbreviated, narrow
    std::string_view named(data::DateItem wide, size_t size, size_t index) const {
        const size_t width = size == 4 ? 0 : size == 5 ? 2 : 1;
        return data::one_of(_texts.at(static_cast<size_t>(wide) + width), index);
    }

    // Up to 400 for each letter, the largest first; the thousands of a year are not written
    static std::string hebrew_number(int64_t n) {
        static constexpr const char* kLetters[3][9] = {{"א", "ב", "ג", "ד", "ה", "ו", "ז", "ח", "ט"}, {"י", "כ", "ל", "מ", "נ", "ס", "ע", "פ", "צ"},
                                                       {"ק", "ר", "ש", "ת", "תק", "תר", "תש", "תת", "תתק"}};
        std::string out;
        n %= 1000;
        if (n >= 100) out += kLetters[2][n / 100 - 1];
        n %= 100;
        if (n == 15 || n == 16) { // not the name of God
            out += n == 15 ? "טו" : "טז";
        } else {
            if (n >= 10) out += kLetters[1][n / 10 - 1];
            if (n % 10) out += kLetters[0][n % 10 - 1];
        }
        constexpr size_t kLetter = 2; // bytes
        if (out.size() == kLetter) return out + "׳";
        return out.empty() ? out : out.insert(out.size() - kLetter, "״");
    }
    static std::string chinese_day(int n) {
        static constexpr const char* kNumbers[] = {"十", "一", "二", "三", "四", "五", "六", "七", "八", "九"};
        const std::string            last = kNumbers[n % 10];
        return n % 10 == 0 && n > 10 ? (n == 20 ? "二" : "三") + last : (n <= 10 ? "初" : n < 20 ? "十" : "廿") + last;
    }
    static std::string roman_month(int n) {
        return std::string(static_cast<size_t>(n / 10), 'x') + std::array{"", "i", "ii", "iii", "iv", "v", "vi", "vii", "viii", "ix"}[static_cast<size_t>(n % 10)];
    }
    void format(std::string_view pattern, const Shown& m, const ZoneText& zone, Parts& out) const {
        using Item = data::DateItem;
        const Skeleton has(pattern);
        each_token(pattern, [&](std::string_view run, bool letters) {
            if (!letters) {
                std::string text;
                for (size_t i = 0; i < run.size(); ++i) {
                    if (run[i] != '\'') text += run[i];
                    else if (i + 1 < run.size() && run[i + 1] == '\'') text += run[i++];
                }
                out.add(Part::Literal, text);
                return;
            }
            const size_t n = run.size();
            switch (const char c = run[0]) {
            case 'G': out.add(Part::Era, named(Item::ErasWide, n, static_cast<size_t>(m.date.era))); break;
            case 'Y': // some texts of CLDR have it, but do not mean the year of the week
            case 'y': {
                const int64_t year = is_lunar(_options.calendar) ? m.date.year_of_cycle() + 1 : m.date.year;
                if (m.written == Written::Hebrew && year > 0) out.add(Part::Year, hebrew_number(year));
                else if (year == 1 && _named_first_year && pattern.find("年") != pattern.npos) out.add(Part::Year, "元");
                else number(out, Part::Year, n == 2 ? year % 100 : year, n);
                break;
            }
            case 'r': number(out, Part::RelatedYear, m.date.year, n); break;
            case 'U': out.add(Part::YearName, data::one_of(_texts.at(Item::YearNames), static_cast<size_t>(m.date.year_of_cycle()))); break;
            case 'M':
            case 'L': {
                const std::string text = n < 3 && m.written == Written::RomanMonths ? roman_month(m.date.month_number)
                                         : n < 3                                    ? digits(m.date.month_number, n)
                                               : std::string(named(c == 'M' ? Item::MonthsWide : Item::MonthsAloneWide, n, static_cast<size_t>(m.date.month)));
                out.add(Part::Month, !m.date.leap ? text : Patterns::filled(n < 3 ? _texts.at(Item::LeapMonthNumeric) : named(Item::LeapMonthWide, n, 0), {text}));
                break;
            }
            case 'E':
            case 'e':
            case 'c': out.add(Part::Weekday, named(c == 'c' ? Item::DaysAloneWide : Item::DaysWide, n, static_cast<size_t>(m.weekday))); break;
            case 'd':
                if (m.written == Written::Hebrew) out.add(Part::Day, hebrew_number(m.date.day));
                else if (m.written == Written::ChineseDays) out.add(Part::Day, chinese_day(m.date.day));
                else number(out, Part::Day, m.date.day, n);
                break;
            case 'B':
            case 'b':
            case 'a': {
                std::string_view text;
                if (c == 'B') {
                    const int minute = m.hour * 60 + (has.has(Field::Minute) ? m.minute : 0), seconds = has.has(Field::Second) ? m.second : 0;
                    int       period = day_period(_name, minute);
                    // Midnight can be the begin and the end of a day: nobody writes its name
                    if (period == 0 || (period == 1 && seconds)) period = day_period(_name, minute + 1);
                    if (period >= 0) text = named(Item::PeriodsWide, n, static_cast<size_t>(period));
                    if (text.empty() && period == 1 && (period = day_period(_name, minute + 1)) >= 0)
                        text = named(Item::PeriodsWide, n, static_cast<size_t>(period));
                }
                out.add(Part::DayPeriod, text.empty() ? named(Item::AmPmWide, n, m.hour >= 12) : text);
                break;
            }
            case 'h': number(out, Part::Hour, (m.hour + 11) % 12 + 1, n); break;
            case 'K': number(out, Part::Hour, m.hour % 12, n); break;
            case 'H': number(out, Part::Hour, m.hour, n); break;
            case 'k': number(out, Part::Hour, m.hour ? m.hour : 24, n); break;
            case 'm': number(out, Part::Minute, m.minute, n); break;
            case 's': number(out, Part::Second, m.second, n); break;
            case 'S': number(out, Part::FractionalSecond, n == 1 ? m.millisecond / 100 : n == 2 ? m.millisecond / 10 : m.millisecond, n); break;
            case 'z':
            case 'O':
            case 'v': out.add(Part::ZoneName, zone ? zone(c, n) : std::string()); break;
            default: break;
            }
        });
    }
};

} // namespace intl

#endif
