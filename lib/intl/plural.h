// The plural forms of numbers and ranges (UTS #35, part 3, language plural rules)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_PLURAL_H
#define LIB_INTL_PLURAL_H

#include "data/plurals.h"

#include <cstddef>
#include <cstdint>
#include <string_view>

namespace intl {

enum class Plural : uint8_t { Zero, One, Two, Few, Many, Other };
inline constexpr const char* kPluralNames[] = {"zero", "one", "two", "few", "many", "other"};

// A number as it is written: "1.50" has i = 1, f = 50, t = 5 and v = 2. "1.2M" and "1.2E6" are 1200000, and e, the
// exponent of compact forms alone, is 6 and 0; "1.5E-2" is 0.015
struct Operands {
    uint64_t i = 0, f = 0, t = 0;
    size_t   v = 0, e = 0;

    constexpr Operands(std::string_view integer, std::string_view fraction, int64_t exponent = 0, bool compact = true) {
        if (exponent < 0) {
            const size_t down = static_cast<size_t>(-exponent), kept = down < integer.size() ? integer.size() - down : 0;
            i = tail(integer.substr(0, kept), {}, 0);
            f = t = tail(integer.substr(kept), fraction, 0);
            v = down + fraction.size();
            while (t && t % 10 == 0) t /= 10;
            return;
        }
        const size_t up = static_cast<size_t>(exponent), moved = up < fraction.size() ? up : fraction.size();
        e = compact ? up : 0;
        i = tail(integer, fraction.substr(0, moved), up - moved);
        f = t = tail(fraction.substr(moved), {}, 0);
        v = fraction.size() - moved;
        while (t && t % 10 == 0) t /= 10;
    }

private:
    // The rules ask for remainders and small values only
    static constexpr uint64_t tail(std::string_view a, std::string_view b, size_t zeros) {
        constexpr uint64_t kMore = 1000000000000000000u; // 10^18
        uint64_t out = 0;
        bool more = false;
        const auto add = [&](char digit) {
            out = out * 10 + static_cast<uint64_t>(digit - '0');
            more |= out >= kMore;
            out %= kMore;
        };
        for (const char c : a) add(c);
        for (const char c : b) add(c);
        if (zeros > 19) zeros = 19; // more change nothing
        for (; zeros > 0; --zeros) add('0');
        return more ? out + kMore : out;
    }
};

namespace data {

// Whether `name` is in a list with spaces between
constexpr bool listed(std::string_view list, std::string_view name) {
    for (size_t at = 0; at < list.size();) {
        size_t end = list.find(' ', at);
        if (end == list.npos) end = list.size();
        if (list.substr(at, end - at) == name) return true;
        at = end + 1;
    }
    return false;
}

// The rules of the locale or the nearest part of its name that has some
template <size_t N> constexpr std::string_view rules(const Rules (&table)[N], std::string_view name) {
    while (!name.empty()) {
        for (const Rules& r : table)
            if (listed(r.languages, name)) return r.rules;
        const size_t end = name.rfind('-');
        name = name.substr(0, end == name.npos ? 0 : end);
    }
    return "";
}

// A relation such as n%10=2..4,9
constexpr bool holds(std::string_view relation, const Operands& n) {
    size_t at = 1;
    const auto number = [&] {
        uint64_t out = 0;
        for (; at < relation.size() && relation[at] >= '0' && relation[at] <= '9'; ++at) out = out * 10 + static_cast<uint64_t>(relation[at] - '0');
        return out;
    };
    uint64_t value = n.i;
    bool whole = true;
    switch (relation[0]) {
    case 'n': whole = n.t == 0; break;
    case 'f': value = n.f; break;
    case 't': value = n.t; break;
    case 'v': value = n.v; break;
    case 'e': value = n.e; break;
    default: break;
    }
    if (relation[at] == '%') {
        ++at;
        value %= number();
    }
    const bool equal = relation[at] != '!';
    at += equal ? 1 : 2;
    bool found = false;
    while (at < relation.size()) {
        const uint64_t first = number();
        uint64_t last = first;
        if (relation.substr(at, 2) == "..") {
            at += 2;
            last = number();
        }
        found |= whole && value >= first && value <= last;
        ++at;
    }
    return found == equal;
}

} // namespace data

constexpr std::string_view cardinal_rules(std::string_view name) { return data::rules(data::kCardinal, name); }
constexpr std::string_view ordinal_rules(std::string_view name) { return data::rules(data::kOrdinal, name); }

constexpr Plural plural_named(std::string_view name) {
    size_t i = 0;
    while (i < static_cast<size_t>(Plural::Other) && name != kPluralNames[i]) ++i;
    return static_cast<Plural>(i);
}

// `rules` are like "one:i=1&v=0;few:n%10=2..4,9|f!=0"
constexpr Plural plural(std::string_view rules, const Operands& n) {
    while (!rules.empty()) {
        const size_t colon = rules.find(':'), end = rules.find(';') == rules.npos ? rules.size() : rules.find(';');
        bool all = true;
        for (size_t at = colon + 1; at <= end;) {
            size_t stop = rules.find_first_of("&|;", at);
            if (stop == rules.npos) stop = rules.size();
            all = all && data::holds(rules.substr(at, stop - at), n);
            if (stop == end || rules[stop] == '|') {
                if (all) return plural_named(rules.substr(0, colon));
                all = true;
            }
            at = stop + 1;
        }
        rules.remove_prefix(end < rules.size() ? end + 1 : end);
    }
    return Plural::Other;
}

// That of a range such as "1–2", from those of its ends
constexpr Plural plural_range(std::string_view name, Plural from, Plural to) {
    const std::string_view rows = data::rules(data::kRanges, name);
    for (size_t at = 0; at + 2 < rows.size(); at += 3)
        if (rows[at] - '0' == static_cast<int>(from) && rows[at + 1] - '0' == static_cast<int>(to)) return static_cast<Plural>(rows[at + 2] - '0');
    return to;
}

} // namespace intl

#endif
