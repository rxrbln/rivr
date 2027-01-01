// The locales of Unicode CLDR, and what each has or inherits
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_LOCALE_H
#define LIB_INTL_LOCALE_H

#include "block.h"
#include "data/locales.h"

#include <iterator>

// Each of these can be 0 to leave its data out; the texts are then codes
#ifndef LIB_INTL_CURRENCIES
#define LIB_INTL_CURRENCIES 1
#endif
#ifndef LIB_INTL_UNITS
#define LIB_INTL_UNITS 1
#endif
#ifndef LIB_INTL_CALENDARS
#define LIB_INTL_CALENDARS 1
#endif
#ifndef LIB_INTL_LANGUAGES
#define LIB_INTL_LANGUAGES 1
#endif
#ifndef LIB_INTL_REGIONS
#define LIB_INTL_REGIONS 1
#endif
#ifndef LIB_INTL_ZONES
#define LIB_INTL_ZONES 1
#endif

#include "data/numbers.h"
#if LIB_INTL_CURRENCIES
#include "data/currencies.h"
#endif
#if LIB_INTL_UNITS
#include "data/units.h"
#endif
#if LIB_INTL_REGIONS
#include "data/regions.h"
#endif
#if LIB_INTL_ZONES
#include "data/zones.h"
#endif

namespace intl {

using Locale = uint16_t; // a number in data::kLocales
inline constexpr Locale kRoot = data::kRoot;
using Area = data::Area<data::kLanguages>;

inline Area numbers(data::kNumbersPacked, data::kNumbersBlocks);
#if LIB_INTL_CURRENCIES
inline Area currencies(data::kCurrenciesPacked, data::kCurrenciesBlocks);
#endif
#if LIB_INTL_UNITS
inline Area units(data::kUnitsPacked, data::kUnitsBlocks);
#endif
#if LIB_INTL_REGIONS
inline Area regions(data::kRegionsPacked, data::kRegionsBlocks);
#endif
#if LIB_INTL_ZONES
inline Area zones(data::kZonesPacked, data::kZonesBlocks);
#endif

// The text that a locale has or inherits; without data() if there is none
inline std::string_view find(Area& area, Locale locale, size_t key) {
    for (;;) {
        const data::Locale& l = data::kLocales[locale];
        const std::string_view text = area.sheet(l.block).find(locale, static_cast<uint16_t>(key));
        if (text.data() || locale == kRoot) return text;
        locale = l.parent;
    }
}

// Calls each(index, text) for texts that have \0 behind them, until it gives true
template <size_t N, class Each> constexpr bool each_text(const char (&texts)[N], Each&& each) {
    size_t index = 0;
    for (size_t at = 0; at + 1 < N; ++index) {
        const std::string_view text(texts + at);
        if (each(index, text)) return true;
        at += text.size() + 1;
    }
    return false;
}

namespace data {
struct NameStarts {
    uint16_t at[std::size(kLocaleOfName) + 1] = {};
    constexpr NameStarts() {
        for (size_t n = 0, i = 0; n + 1 < std::size(at); ++n) {
            while (kNames[i++]) {}
            at[n + 1] = static_cast<uint16_t>(i);
        }
    }
};
static_assert(sizeof kNames <= 0x10000);
inline constexpr NameStarts kNameStarts;
} // namespace data

// The locale of this name, without extensions; false if there is none
inline bool find_locale(std::string_view name, Locale& out) {
    size_t lo = 0, hi = std::size(data::kLocaleOfName);
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2, at = data::kNameStarts.at[mid];
        const int order = std::string_view(data::kNames + at, data::kNameStarts.at[mid + 1] - at - 1u).compare(name);
        if (order == 0) {
            out = data::kLocaleOfName[mid];
            return true;
        }
        if (order < 0) lo = mid + 1;
        else hi = mid;
    }
    return false;
}

// ECMA-402 9.2.2, BestAvailableLocale: cuts `name` from behind until there is such a locale, to nothing if there is none
inline Locale best_available(std::string_view& name) {
    Locale out = kRoot;
    while (!name.empty() && !find_locale(name, out)) {
        size_t end = name.rfind('-');
        if (end == name.npos) end = 0;
        if (end >= 2 && name[end - 2] == '-') end -= 2; // the letter of an extension goes, too
        name = name.substr(0, end);
    }
    return out;
}

} // namespace intl

#endif
