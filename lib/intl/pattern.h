// The pattern of a locale for a skeleton, the fields that are wanted of a date and time (UTS #35, part 4, "Matching Skeletons")
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_PATTERN_H
#define LIB_INTL_PATTERN_H

#include "calendar.h"
#include "number.h"
#include "data/dates.h"

#include <cstdlib>
#include <string>
#include <vector>

namespace intl {

// In the order of CLDR's fields: the larger ones first, from DayPeriod on they are a time
enum class Field : uint8_t { Era, Year, Quarter, Month, Week, WeekOfMonth, Weekday, DayOfYear, WeekdayOfMonth, Day, DayPeriod, Hour, Minute, Second, Fraction, Zone };
inline constexpr size_t kFields = 16;
constexpr unsigned      mask_of(Field f) { return 1u << static_cast<unsigned>(f); }
inline constexpr unsigned kDateFields = mask_of(Field::DayPeriod) - 1, kTimeFields = (1u << kFields) - 1 - kDateFields;

namespace data {

// How far two ways to write a field are from each other is the difference of their types; numbers are above 0, names below
inline constexpr int kDelta = 0x10, kNarrow = -0x101, kShorter = -0x102, kShort = -0x103, kLong = -0x104, kNumeric = 0x100;
struct Letter {
    char    letter;
    Field   field;
    int16_t type;
    uint8_t least; // so many of the letter at least
};
inline constexpr Letter kLetters[] = {
    {'G', Field::Era, kShort, 1},
    {'G', Field::Era, kLong, 4},
    {'G', Field::Era, kNarrow, 5},
    {'y', Field::Year, kNumeric, 1},
    {'Y', Field::Year, kNumeric + kDelta, 1},
    {'u', Field::Year, kNumeric + 2 * kDelta, 1},
    {'r', Field::Year, kNumeric + 3 * kDelta, 1},
    {'U', Field::Year, kShort, 1},
    {'U', Field::Year, kLong, 4},
    {'U', Field::Year, kNarrow, 5},
    {'Q', Field::Quarter, kNumeric, 1},
    {'M', Field::Month, kNumeric, 1},
    {'M', Field::Month, kShort, 3},
    {'M', Field::Month, kLong, 4},
    {'M', Field::Month, kNarrow, 5},
    {'L', Field::Month, kNumeric + kDelta, 1},
    {'L', Field::Month, kShort - kDelta, 3},
    {'L', Field::Month, kLong - kDelta, 4},
    {'L', Field::Month, kNarrow - kDelta, 5},
    {'w', Field::Week, kNumeric, 1},
    {'W', Field::WeekOfMonth, kNumeric, 1},
    {'E', Field::Weekday, kShort, 1},
    {'E', Field::Weekday, kLong, 4},
    {'E', Field::Weekday, kNarrow, 5},
    {'E', Field::Weekday, kShorter, 6},
    {'c', Field::Weekday, kNumeric + 2 * kDelta, 1},
    {'c', Field::Weekday, kShort - 2 * kDelta, 3},
    {'c', Field::Weekday, kLong - 2 * kDelta, 4},
    {'c', Field::Weekday, kNarrow - 2 * kDelta, 5},
    {'c', Field::Weekday, kShorter - 2 * kDelta, 6},
    {'e', Field::Weekday, kNumeric + kDelta, 1},
    {'e', Field::Weekday, kShort - kDelta, 3},
    {'e', Field::Weekday, kLong - kDelta, 4},
    {'e', Field::Weekday, kNarrow - kDelta, 5},
    {'e', Field::Weekday, kShorter - kDelta, 6},
    {'d', Field::Day, kNumeric, 1},
    {'D', Field::DayOfYear, kNumeric, 1},
    {'F', Field::WeekdayOfMonth, kNumeric, 1},
    {'a', Field::DayPeriod, kShort, 1},
    {'a', Field::DayPeriod, kLong, 4},
    {'a', Field::DayPeriod, kNarrow, 5},
    {'b', Field::DayPeriod, kShort - kDelta, 1},
    {'b', Field::DayPeriod, kLong - kDelta, 4},
    {'b', Field::DayPeriod, kNarrow - kDelta, 5},
    {'B', Field::DayPeriod, kShort - 3 * kDelta, 1},
    {'B', Field::DayPeriod, kLong - 3 * kDelta, 4},
    {'B', Field::DayPeriod, kNarrow - 3 * kDelta, 5},
    {'H', Field::Hour, kNumeric + 10 * kDelta, 1},
    {'k', Field::Hour, kNumeric + 11 * kDelta, 1},
    {'h', Field::Hour, kNumeric, 1},
    {'K', Field::Hour, kNumeric + kDelta, 1},
    {'m', Field::Minute, kNumeric, 1},
    {'s', Field::Second, kNumeric, 1},
    {'A', Field::Second, kNumeric + kDelta, 1},
    {'S', Field::Fraction, kNumeric, 1},
    {'v', Field::Zone, kShort - 2 * kDelta, 1},
    {'v', Field::Zone, kLong - 2 * kDelta, 4},
    {'z', Field::Zone, kShort, 1},
    {'z', Field::Zone, kLong, 4},
    {'O', Field::Zone, kShort - kDelta, 1},
    {'O', Field::Zone, kLong - kDelta, 4},
};

constexpr const Letter* letter_of(char c, size_t length) { // null for a letter that stands for itself
    const Letter* found = nullptr;
    for (const Letter& l : kLetters)
        if (l.letter == c && (!found || l.least <= length)) found = &l;
    return found;
}

} // namespace data

// Calls each(text, letters) for what a pattern consists of: runs of one letter, and all between them as it is written, with its quotes
template <class Each> constexpr void each_token(std::string_view pattern, Each&& each) {
    const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
    for (size_t at = 0; at < pattern.size();) {
        size_t end = at;
        if (letter(pattern[at])) {
            while (end < pattern.size() && pattern[end] == pattern[at]) ++end;
            each(pattern.substr(at, end - at), true);
        } else {
            for (bool quoted = false; end < pattern.size() && (quoted || !letter(pattern[end])); ++end)
                if (pattern[end] == '\'') quoted = !quoted;
            each(pattern.substr(at, end - at), false);
        }
        at = end;
    }
}

// The fields of a skeleton, or those that a pattern has
struct Skeleton {
    struct Of {
        char    letter = 0;
        uint8_t size = 0, least = 0;
        int16_t type = 0;
    };
    Of fields[kFields];

    Skeleton() = default;
    explicit Skeleton(std::string_view text) {
        each_token(text, [&](std::string_view run, bool letters) {
            if (const data::Letter* l = letters ? data::letter_of(run[0], run.size()) : nullptr) set(*l, run.size());
        });
        if (has(Field::Minute) && has(Field::Fraction) && !has(Field::Second)) set(*data::letter_of('s', 1), 1);
        if (!has(Field::Hour)) return;
        if (const char hour = (*this)[Field::Hour].letter; hour != 'h' && hour != 'K') (*this)[Field::DayPeriod] = {};
        else if (!has(Field::DayPeriod)) set(*data::letter_of('a', 1), 1);
    }

    Of&       operator[](Field f) { return fields[static_cast<size_t>(f)]; }
    const Of& operator[](Field f) const { return fields[static_cast<size_t>(f)]; }
    bool      has(Field f) const { return (*this)[f].type != 0; }
    unsigned  mask() const {
        unsigned out = 0;
        for (size_t i = 0; i < kFields; ++i) out |= (fields[i].type ? 1u : 0u) << i;
        return out;
    }
    char first() const { // its first field's
        for (const Of& f : fields)
            if (f.type) return f.letter;
        return 0;
    }
    bool same_base(const Skeleton& other) const {
        return all(other, [](const Of& a, const Of& b) { return a.letter == b.letter && a.least == b.least; });
    }
    bool same_types(const Skeleton& other) const {
        return all(other, [](const Of& a, const Of& b) { return a.type == b.type; });
    }
    bool operator==(const Skeleton& other) const {
        return all(other, [](const Of& a, const Of& b) { return a.letter == b.letter && a.size == b.size; });
    }
    std::string text() const {
        std::string out;
        for (const Of& f : fields) out.append(f.size, f.letter);
        return out;
    }

private:
    template <class Same> bool all(const Skeleton& other, Same&& same) const {
        for (size_t i = 0; i < kFields; ++i)
            if (!same(fields[i], other.fields[i])) return false;
        return true;
    }
    void set(const data::Letter& l, size_t size) {
        const int16_t type = static_cast<int16_t>(l.type + (l.type > 0 ? static_cast<int>(size) : 0));
        (*this)[l.field] = {l.letter, static_cast<uint8_t>(size), l.least, type};
    }
};

inline Area dates(data::kDatesPacked, data::kDatesBlocks);

// The texts of a calendar: its own, those that the ones besides the Gregorian share, or those of the Gregorian
struct DateTexts {
    Locale   locale = kRoot;
    Calendar calendar = Calendar::Gregorian;

    // Empty if there is none
    std::string_view at(size_t key) const {
#if LIB_INTL_CALENDARS
        if (calendar != Calendar::Gregorian)
            for (const Calendar c : {calendar, Calendar::Generic})
                if (const std::string_view text = find(calendars, locale, (static_cast<size_t>(c) - 1) * data::kDateItems + key); text.data()) return text;
#endif
        return find(dates, locale, key);
    }
    std::string_view at(data::DateItem item) const { return at(static_cast<size_t>(item)); }
};

// All patterns of a locale, and the best one for a skeleton
class Patterns {
public:
    Patterns(DateTexts texts, char hour) : _texts(texts), _hour(hour), _decimal(".") {
        // The order decides between patterns that are as good as each other
        for (const char* c = "GyQMwWEDFdaHmsSv"; *c; ++c) add(std::string_view(c, 1), nullptr);
        for (size_t i = 0; i < 8; ++i) add(data::one_of(_texts.at(i), 0), nullptr);
        each_text(data::kSkeletons, [&](size_t i, std::string_view name) {
            if (const std::string_view pattern = _texts.at(data::kDateOfSkeleton + i); !pattern.empty()) {
                const Skeleton skeleton(name);
                add(data::one_of(pattern, 0), &skeleton);
            }
            return false;
        });
        for (std::vector<Entry>& with : _lists) _all.insert(_all.end(), with.begin(), with.end());
    }
    void set_decimal(std::string_view text) { _decimal = text; }

    std::string best(std::string_view wanted) {
        _wanted = Skeleton(wanted);
        Match match;
        nearest(~0u, match);
        if (!match.entry) return {};
        if (!match.missing && !match.extra) return adjusted(match.entry->pattern, match.entry, false);
        const unsigned needed = _wanted.mask();
        const std::string date = appended(needed & kDateFields), time = appended(needed & kTimeFields);
        if (date.empty() || time.empty()) return date + time;
        const Skeleton::Of& month = _wanted[Field::Month];
        const auto of = [](data::DateItem first, size_t n) { return static_cast<size_t>(first) + n; };
        const size_t length = month.least == 4 ? (_wanted.has(Field::Weekday) ? 0 : 1) : month.least == 3 ? 2 : 3;
        std::string_view glue = _texts.at(of(data::DateItem::JoinFull, length));
        // A word behind the time can be in both
        if (const size_t behind = glue.rfind("{0}") + 3; behind < glue.size() && time.size() >= glue.size() - behind &&
                                                         time.compare(time.size() - (glue.size() - behind), glue.npos, glue.substr(behind)) == 0)
            glue = glue.substr(0, behind);
        return filled(glue, {time, date});
    }

    // {0}, {1} ... of `text` replaced
    static std::string filled(std::string_view text, std::initializer_list<std::string_view> with) {
        std::string out;
        for (size_t at = 0; at < text.size();) {
            if (text[at] == '{' && at + 2 < text.size() && text[at + 2] == '}' && static_cast<size_t>(text[at + 1] - '0') < with.size()) {
                out += with.begin()[text[at + 1] - '0'];
                at += 3;
            } else {
                out += text[at++];
            }
        }
        return out;
    }

private:
    struct Entry {
        Skeleton         skeleton;
        std::string_view pattern;
        bool             specified; // the skeleton is its own, and not made from the pattern
    };
    struct Match {
        const Entry* entry = nullptr;
        unsigned     missing = 0, extra = 0;
    };

    DateTexts          _texts;
    char               _hour; // that the locale uses
    std::string        _decimal;
    std::vector<Entry> _lists[52], _all; // by the first letter
    Skeleton           _wanted;

    void add(std::string_view pattern, const Skeleton* own) {
        const Skeleton skeleton = own ? *own : Skeleton(pattern);
        const char     c = skeleton.first();
        if (!c) return;
        std::vector<Entry>& list = _lists[c >= 'a' ? 26 + c - 'a' : c - 'A'];
        for (const Entry& e : list)
            if (e.skeleton.same_base(skeleton)) {
                if (!e.specified && !own) return;
                break;
            }
        for (const Entry& e : list)
            if (e.skeleton == skeleton) {
                if (!own || e.specified) return;
                break;
            }
        for (Entry& e : list)
            if (e.skeleton.same_base(skeleton) && e.skeleton.same_types(skeleton)) {
                e.pattern = pattern;
                e.specified = own != nullptr;
                return;
            }
        list.push_back({skeleton, pattern, own != nullptr});
    }

    void nearest(unsigned include, Match& out) const {
        int      best = 0x7fffffff;
        unsigned missing_then = 0;
        out = {};
        for (const Entry& e : _all) {
            // A year of two digits is only right if it is asked for
            const Skeleton::Of &wanted_year = _wanted[Field::Year], &year = e.skeleton[Field::Year];
            if (wanted_year.type > 0 && year.type > 0 && year.size == 2 && wanted_year.size != 2) continue;
            int      distance = 0;
            unsigned missing = 0, extra = 0;
            for (size_t i = 0; i < kFields; ++i) {
                const int mine = include >> i & 1u ? _wanted.fields[i].type : 0, other = e.skeleton.fields[i].type;
                if (mine == other) continue;
                if (!mine) distance += 0x10000, extra |= 1u << i;
                else if (!other) distance += 0x1000, missing |= 1u << i;
                else distance += std::abs(mine - other);
            }
            if (distance > best || (distance == best && missing <= missing_then)) continue;
            best = distance;
            missing_then = missing;
            out = {&e, missing, extra};
            if (distance == 0) break;
        }
    }

    // The pattern with its fields as long as they are wanted
    std::string adjusted(std::string_view pattern, const Entry* from, bool with_fraction) const {
        std::string out;
        each_token(pattern, [&](std::string_view run, bool letters) {
            const data::Letter* l = letters ? data::letter_of(run[0], run.size()) : nullptr;
            if (!l) {
                out += run;
                return;
            }
            const Skeleton::Of& wanted = _wanted[l->field];
            if (with_fraction && l->field == Field::Second) {
                out += run;
                out += _decimal;
                out.append(_wanted[Field::Fraction].size, 'S');
                return;
            }
            if (!wanted.type) {
                out += run;
                return;
            }
            size_t size = wanted.letter == 'E' && wanted.size < 3 ? 3 : wanted.size;
            if (l->field == Field::Minute || l->field == Field::Second) {
                size = run.size();
            } else if (from->specified && wanted.letter != 'c' && wanted.letter != 'e') {
                const size_t own = from->skeleton[l->field].size;
                if (own == size || (l->type > 0) != (wanted.type > 0)) size = run.size();
            }
            const bool as_is = l->field == Field::Hour || l->field == Field::Month || l->field == Field::Weekday ||
                               (l->field == Field::Year && wanted.letter != 'Y');
            char c = as_is ? run[0] : wanted.letter;
            if (c == 'E' && size < 3) c = 'e';
            if (l->field == Field::Hour) {
                const auto is = [&](char a, char b) { return (wanted.letter == a && _hour == b) || (wanted.letter == b && _hour == a); };
                if (wanted.letter == _hour || is('h', 'K') || is('H', 'k')) c = _hour;
            }
            out.append(size, c);
        });
        return out;
    }

    // The pattern for some of the fields, and behind it those that it lacks
    std::string appended(unsigned fields) const {
        if (!fields) return {};
        Match match;
        nearest(fields, match);
        if (!match.entry) return {};
        std::string out = adjusted(match.entry->pattern, match.entry, false);
        constexpr unsigned kFraction = mask_of(Field::Fraction), kBoth = kFraction | mask_of(Field::Second);
        for (unsigned last = 0; match.missing && match.missing != last;) {
            if ((match.missing & kBoth) == kFraction && (fields & kBoth) == kBoth) {
                out = adjusted(out, match.entry, true);
                match.missing &= ~kFraction;
                continue;
            }
            last = match.missing;
            nearest(last, match);
            if (!match.entry) break;
            const std::string more = adjusted(match.entry->pattern, match.entry, false);
            unsigned          found = last & ~match.missing;
            size_t            top = 0;
            while (found >>= 1) ++top;
            static constexpr data::DateItem kAppend[kFields] = {
                data::DateItem::AppendEra,       data::DateItem::AppendYear,   data::DateItem::AppendQuarter,  data::DateItem::AppendMonth,
                data::DateItem::AppendWeek,      data::DateItem::FullTime,     data::DateItem::AppendDayOfWeek, data::DateItem::FullTime,
                data::DateItem::FullTime,        data::DateItem::AppendDay,    data::DateItem::FullTime,        data::DateItem::AppendHour,
                data::DateItem::AppendMinute,    data::DateItem::AppendSecond, data::DateItem::FullTime,        data::DateItem::AppendTimezone};
            const std::string_view how = kAppend[top] == data::DateItem::FullTime ? "{0} \u251c{2}: {1}\u2524" : _texts.at(kAppend[top]);
            const size_t           names = static_cast<size_t>(data::DateItem::NameEra);
            const std::string      name = top == static_cast<size_t>(Field::Fraction)
                                              ? "'F14'"
                                              : "'" + std::string(_texts.at(names + top - (top > static_cast<size_t>(Field::Fraction)))) + "'";
            out = filled(how, {out, more, name});
        }
        return out;
    }
};

} // namespace intl

#endif
