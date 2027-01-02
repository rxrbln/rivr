// What is usual in the regions (UTS #35, part 4: calendars, hours, weeks), and the direction of the scripts
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_PLACES_H
#define LIB_INTL_PLACES_H

#include "data/places.h"
#include "subtags.h"

#include <optional>

namespace intl {

namespace data {

// What is behind "key=" in such a list; without data() if it is not there
template <size_t N> std::string_view of_place(const char (&list)[N], std::string_view key) {
    std::string_view out;
    each_text(list, [&](size_t, std::string_view known) {
        if (known.size() <= key.size() || known[key.size()] != '=' || known.substr(0, key.size()) != key) return false;
        out = known.substr(key.size() + 1);
        return true;
    });
    return out;
}

} // namespace data

// The region of a subdivision such as uszzzz or gbsct (ECMA-402 15.5.7), "" if it is none
inline std::string region_of_subdivision(std::string_view value) {
    const auto   digit = [](char c) { return c >= '0' && c <= '9'; };
    const auto   letter = [](char c) { return c >= 'a' && c <= 'z'; };
    const size_t size = !value.empty() && digit(value[0]) ? 3 : 2;
    if (value.size() <= size || value.size() > size + 4) return {};
    Subtags tag;
    tag.language = "und";
    for (size_t i = 0; i < value.size(); ++i) {
        if (i < size ? !(size == 3 ? digit(value[i]) : letter(value[i])) : !digit(value[i]) && !letter(value[i])) return {};
        if (i < size) tag.region += letter(value[i]) ? static_cast<char>(value[i] - 32) : value[i];
    }
    canonicalize(tag);
    return tag.region;
}

// The regions whose customs a locale has (ECMA-402 15.5.8): `over` goes before `region`
struct Place {
    std::string language, over, region;

    // With the values of -u-rg- and -u-sd-
    explicit Place(Subtags tag, std::string_view rg = {}, std::string_view sd = {}) : language(tag.language), over(region_of_subdivision(rg)) {
        if (tag.region.empty()) tag.region = region_of_subdivision(sd);
        if (tag.region.empty()) maximize(tag);
        region = tag.region.empty() ? "001" : tag.region;
    }
    // The first that there is: for the language in a region, or for the region
    template <size_t N> std::string_view find(const char (&list)[N]) const {
        for (const std::string* r : {&over, &region}) {
            if (r->empty()) continue;
            std::string_view out = data::of_place(list, language + '-' + *r);
            if (!out.data()) out = data::of_place(list, *r);
            if (out.data()) return out;
        }
        return {};
    }
    // The letters of the hours in use, the usual one first: h is 1 to 12, H is 0 to 23, K is 0 to 11, k is 1 to 24
    std::string_view hours() const {
        const std::string_view out = find(data::kHoursOfPlace);
        return out.data() ? out : "H";
    }
    // Days from 1 for Monday to 7: the first one of a week, and behind it those of the weekend
    std::string_view week() const {
        const std::string_view out = find(data::kWeekOfPlace);
        return out.data() ? out : data::of_place(data::kWeekOfPlace, "001");
    }
    // The calendars in use, by their places in data::kCalendars from the letter a on
    std::string_view calendars() const {
        const std::string_view out = find(data::kCalendarsOfPlace);
        return out.empty() ? "a" : out;
    }
};

// Whether a locale is written from right to left, nothing if its script is not known
inline std::optional<bool> right_to_left(Subtags tag) {
    if (tag.script.empty()) maximize(tag);
    const auto in = [&](std::string_view scripts) {
        for (size_t i = 0; i < scripts.size(); i += 4)
            if (scripts.substr(i, 4) == tag.script) return true;
        return false;
    };
    if (in(data::kRightToLeft)) return true;
    if (in(data::kLeftToRight)) return false;
    return std::nullopt;
}

} // namespace intl

#endif
