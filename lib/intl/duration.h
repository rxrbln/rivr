// Durations such as "1 hr, 5 min" or "1:05:00" (ECMA-402 13)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_DURATION_H
#define LIB_INTL_DURATION_H

#include "phrase.h"

namespace intl {

inline constexpr size_t      kDurationUnits = 10;
inline constexpr const char* kDurationUnitNames[kDurationUnits] = {"year", "month", "week", "day", "hour", "minute", "second", "millisecond", "microsecond", "nanosecond"};

using Duration = std::array<double, kDurationUnits>; // whole numbers of one sign

// ECMA-402 13.5.4, IsValidDuration
inline bool is_valid(const Duration& d) {
    constexpr double   kMostCalendar = 4294967296.0, kMostSeconds = 9007199254740992.0; // 2^32, 2^53
    constexpr uint64_t kInSecond[] = {86400, 3600, 60, 1}, kOfSecond[] = {1000, 1000000, 1000000000};
    bool               minus = false, plus = false;
    uint64_t           seconds = 0, rest = 0; // what is less than a second, in nanoseconds
    for (size_t i = 0; i < kDurationUnits; ++i) {
        const double v = std::fabs(d[i]);
        minus |= d[i] < 0, plus |= d[i] > 0;
        if (i < 3) {
            if (!(v < kMostCalendar)) return false;
        } else if (i < 7) {
            if (!(v * static_cast<double>(kInSecond[i - 3]) < kMostSeconds)) return false;
            seconds += static_cast<uint64_t>(v) * kInSecond[i - 3];
        } else {
            const uint64_t size = kOfSecond[i - 7];
            if (!(v < kMostSeconds * static_cast<double>(size))) return false;
            // A long division, as a double of this size is exact in two parts only
            const double   high = std::floor(v / kMostCalendar);
            const uint64_t h = static_cast<uint64_t>(high), low = (h % size << 32) + static_cast<uint64_t>(v - high * kMostCalendar);
            seconds += (h / size << 32) + low / size;
            rest += low % size * (1000000000 / size);
        }
    }
    return !(minus && plus) && seconds + rest / 1000000000 < static_cast<uint64_t>(kMostSeconds);
}

struct DurationOptions {
    enum class Style : uint8_t { Long, Short, Narrow, Numeric, TwoDigit, Fractional };
    struct Unit {
        Style style = Style::Short;
        bool  always = false;
    };
    std::array<Unit, kDurationUnits> units;
    int                              fraction_digits = -1; // as many as there are
    size_t                           system = 0;
};

class DurationFormat : public DurationOptions {
    using Style = DurationOptions::Style;
    enum Place : size_t { Hours = 4, Minutes, Seconds, Milliseconds };

public:
    DurationFormat() = default;
    DurationFormat(std::string_view name, Locale locale, const DurationOptions& options, Width list)
        : DurationOptions(options), _name(name), _locale(locale), _list(name, locale, ListType::Unit, list) {
        _separator = find(phrases, locale, data::kPhraseOfClock);
        if (_separator.empty()) _separator = ":";
    }

    void format(const Duration& d, Parts& out) const {
        const bool         minus = std::any_of(d.begin(), d.end(), [](double v) { return v < 0; });
        bool               signed_yet = false;
        std::vector<Parts> all;
        // Only the first number has the sign of the duration
        const auto write = [&](size_t unit, Decimal number, NumberOptions options, Parts& to) {
            number.negative = minus;
            options.sign = signed_yet ? Sign::Never : Sign::Auto;
            signed_yet = true;
            options.system = system;
            to.unit = static_cast<int8_t>(unit);
            NumberFormat(_name, _locale, options).format(std::move(number), to);
            to.unit = -1;
        };
        for (size_t i = 0; i < kDurationUnits; ++i) {
            if (is_numeric(i)) {
                Parts clock(out.wanted);
                this->clock(d, i, clock, write);
                if (!clock.text.empty()) all.push_back(std::move(clock));
                break;
            }
            const bool    whole = i < Seconds || i + 1 == kDurationUnits || units[i + 1].style != Style::Fractional;
            NumberOptions options;
            Decimal       number(std::fabs(d[i]));
            if (!whole) number = with_fraction(d, i), fraction(options);
            if (!number.is_zero() || units[i].always) {
                options.style = intl::Style::Unit;
                options.unit = find_unit(kDurationUnitNames[i]);
                options.unit_width = static_cast<Width>(units[i].style);
                all.emplace_back(out.wanted);
                write(i, std::move(number), options, all.back());
            }
            if (!whole) break;
        }
        _list.format(all.size(), [&](size_t i) { return std::string_view(all[i].text); }, [&](size_t i) { out.add(all[i]); },
                     [&](std::string_view text) { out.add(Part::Literal, text); });
    }

private:
    std::string      _name;
    Locale           _locale = kRoot;
    ListFormat       _list;
    std::string_view _separator = ":";

    bool is_numeric(size_t i) const { return i >= Hours && i <= Seconds && (units[i].style == Style::Numeric || units[i].style == Style::TwoDigit); }
    void fraction(NumberOptions& options) const {
        options.min_fraction = fraction_digits < 0 ? 0 : fraction_digits;
        options.max_fraction = fraction_digits < 0 ? 9 : fraction_digits;
        options.mode = Rounding::Trunc;
    }
    // The unit i with all smaller ones behind the point
    static Decimal with_fraction(const Duration& d, size_t i) {
        double whole = std::fabs(d[i]), rest = 0, unit = 1;
        for (size_t k = i + 1; k < kDurationUnits; ++k) unit *= 1e3;
        const double size = unit; // in nanoseconds
        for (size_t k = i + 1; k < kDurationUnits; ++k) {
            unit /= 1e3;
            const double v = std::fabs(d[k]), part = std::fmod(v, size / unit);
            whole += (v - part) / (size / unit);
            rest += part * unit;
        }
        whole += std::floor(rest / size);
        std::string digits = std::to_string(static_cast<int64_t>(std::fmod(rest, size)));
        digits.insert(0, (kDurationUnits - 1 - i) * 3 - digits.size(), '0');
        return Decimal(std::to_string(static_cast<int64_t>(whole)) + '.' + digits, false);
    }

    template <class Write> void clock(const Duration& d, size_t first, Parts& out, Write&& write) const {
        const bool    parts_of_second = std::any_of(d.begin() + Milliseconds, d.end(), [](double v) { return v != 0; });
        const Decimal seconds = parts_of_second ? with_fraction(d, Seconds) : Decimal(std::fabs(d[Seconds]));
        const bool    hours = first == Hours && (d[Hours] != 0 || units[Hours].always), with_seconds = !seconds.is_zero() || units[Seconds].always;
        const bool    minutes = first <= Minutes && ((hours && with_seconds) || d[Minutes] != 0 || units[Minutes].always);
        const auto    one = [&](size_t i, const Decimal& number) {
            NumberOptions options;
            options.grouping = Grouping::Never;
            options.min_integer = units[i].style == Style::TwoDigit ? 2 : 1;
            if (i == Seconds) fraction(options);
            if (i != first && (i == Minutes ? hours : minutes)) out.add(Part::Literal, _separator);
            write(i, number, options, out);
        };
        if (hours) one(Hours, Decimal(std::fabs(d[Hours])));
        if (minutes) one(Minutes, Decimal(std::fabs(d[Minutes])));
        if (with_seconds) one(Seconds, seconds);
    }
};

// "P1Y2M3W4DT5H6M7.5S" (Temporal, ParseTemporalDurationString); only the last one of the time can have a fraction
inline bool parse_duration(std::string_view text, Duration& out) {
    out = {};
    size_t     at = 0;
    bool       minus = false, any = false, time = false;
    const auto lower = [&](size_t i) { return i < text.size() ? static_cast<char>(text[i] | 0x20) : '\0'; };
    if (!text.empty() && (text[0] == '+' || text[0] == '-')) minus = text[at++] == '-';
    if (lower(at++) != 'p') return false;
    size_t next = 0; // the units are in their order
    while (at < text.size()) {
        if (!time && lower(at) == 't') {
            time = true, any = false, next = 4, ++at;
            continue;
        }
        const size_t from = at;
        while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
        if (at == from || at == text.size()) return false;
        double value = 0;
        if (std::from_chars(text.data() + from, text.data() + at, value).ec != std::errc()) return false; // beyond all limits
        std::string_view fraction;
        if (text[at] == '.' || text[at] == ',') {
            const size_t begin = ++at;
            while (at < text.size() && text[at] >= '0' && text[at] <= '9') ++at;
            fraction = text.substr(begin, at - begin);
            constexpr size_t kMostDigits = 9;
            if (fraction.empty() || fraction.size() > kMostDigits || !time) return false;
        }
        constexpr std::string_view kLetters = "ymwdhms";
        const size_t               unit = kLetters.find(lower(at++), next);
        if (unit == kLetters.npos || (!time && unit > 3)) return false;
        out[unit] = value;
        next = unit + 1, any = true;
        if (fraction.empty()) continue;
        if (at != text.size()) return false;
        // In nanoseconds, at most an hour of them
        int64_t rest = 0;
        for (size_t i = 0; i < 9; ++i) rest = rest * 10 + (i < fraction.size() ? fraction[i] - '0' : 0);
        rest *= unit == 4 ? 3600 : unit == 5 ? 60 : 1;
        constexpr int64_t kSizes[] = {60000000000, 1000000000, 1000000, 1000, 1};
        for (size_t i = 0; i < std::size(kSizes); ++i)
            if (5 + i > unit) out[5 + i] = static_cast<double>(rest / kSizes[i]), rest %= kSizes[i];
    }
    if (!any) return false;
    if (minus)
        for (double& v : out) v = v == 0 ? 0 : -v;
    return is_valid(out);
}

} // namespace intl

#endif
