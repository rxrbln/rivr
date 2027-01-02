// Names of time zones (UTS #35, part 4, clause 7), as ICU finds them
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_ZONE_H
#define LIB_INTL_ZONE_H

#include "number.h"
#include "subtags.h"

#include <functional>

namespace intl {

struct ZoneTime {
    int  offset = 0; // seconds east of UTC
    bool summer = false;
};
// Says what the clocks of a zone show at a point in time, in seconds since 1970; false if the zone is not known
using ZoneClock = std::function<bool(std::string_view zone, int64_t utc, ZoneTime& out)>;

#if LIB_INTL_REGIONS
// The name of a region such as DE, or its code
inline std::string_view region_name(Locale locale, std::string_view code) {
    std::string_view out = code;
    each_text(data::kRegions, [&](size_t i, std::string_view known) {
        if (known != code) return false;
        if (const std::string_view name = find(regions, locale, 2 * i); name.data()) out = name;
        return true;
    });
    return out;
}
#else
inline std::string_view region_name(Locale, std::string_view code) { return code; }
#endif

// Calls put(name) for the zones besides UTC, by the names of CLDR
template <class Put> void each_zone([[maybe_unused]] Put&& put) {
#if LIB_INTL_ZONES
    each_text(data::kZoneNames, [&](size_t, std::string_view name) {
        if (name.find('/') != name.npos && name != "Etc/GMT" && name != "Etc/UTC") put(name);
        return false;
    });
#endif
}

// Calls put(name) for the zones of a region
template <class Put> void each_zone_of([[maybe_unused]] std::string_view region, [[maybe_unused]] Put&& put) {
#if LIB_INTL_ZONES
    each_text(data::kZoneNames, [&](size_t i, std::string_view name) {
        if (data::kZones[i].region == region) put(name);
        return false;
    });
#endif
}

class ZoneNames {
public:
    ZoneNames() = default;
    // The locale with its tag, the numbering system for offsets, in data::kSystems, and the zone by its name in the tz database
    ZoneNames(std::string_view tag, Locale locale, size_t system, std::string_view zone)
        : _tag(tag), _name(zone), _locale(locale), _digits(data::kSystems[system].digits) {
#if LIB_INTL_ZONES
        if (!find_name(data::kZoneNames, zone, _zone) && find_name(data::kOtherZoneNames, zone, _zone)) _zone = data::kZoneOfOther[_zone];
#endif
    }

    // What the letter z, O or v of a pattern stands for; four of them are for the long name
    std::string text(int64_t utc, [[maybe_unused]] char letter, size_t size, const ZoneClock& clock) const {
        ZoneTime now;
        if (!clock(_name, utc, now)) return {};
        std::string out;
#if LIB_INTL_ZONES
        if (letter != 'O' && _zone != kNone) out = letter == 'z' ? std::string(specific(utc, now, size == 4)) : generic(utc, now, size == 4, clock);
#endif
        return out.empty() ? offset(now.offset, size == 4) : out;
    }

    // Such as GMT+1, or long GMT+01:00
    std::string offset(int seconds, bool wide) const {
        std::string_view hours = format(Item::HourFormat, "+HH:mm;-HH:mm");
        const size_t     half = hours.find(';');
        std::string      text;
        if (half == hours.npos) return "GMT";
        hours = seconds < 0 ? hours.substr(half + 1) : hours.substr(0, half);
        const unsigned all = static_cast<unsigned>(seconds < 0 ? -seconds : seconds), h = all / 3600, m = all / 60 % 60, s = all % 60;
        const size_t   first = std::min(hours.find('H'), hours.size()), behind = std::min(hours.find_last_of('H') + 1, hours.size());
        const size_t   minutes = std::max(behind, std::min(hours.find('m'), hours.size()));
        const auto     between = hours.substr(behind, minutes - behind);
        text = hours.substr(0, first);
        add_number(text, h, wide ? 2 : 1);
        if (wide || m || s) {
            text += between;
            add_number(text, m, 2);
            if (s) text += between, add_number(text, s, 2);
            text += hours.substr(std::min(hours.find_last_of('m') + 1, hours.size()));
        }
        return filled(format(Item::GmtFormat, "GMT{0}"), text, {});
    }

private:
    static constexpr size_t kNone = ~size_t{0};

    std::string _tag, _name;
    Locale      _locale = kRoot;
    const char* _digits = data::kSystems[0].digits;
    size_t      _zone = kNone;

    void add_number(std::string& out, unsigned number, size_t least) const {
        const std::string text = std::to_string(number);
        const size_t      size = std::string_view(_digits).size() / 10;
        for (size_t i = text.size(); i < least; ++i) out.append(_digits, size);
        for (const char c : text) out.append(_digits + static_cast<size_t>(c - '0') * size, size);
    }
    static std::string filled(std::string_view pattern, std::string_view first, std::string_view second) {
        std::string out;
        for (size_t i = 0; i < pattern.size(); ++i) {
            if (pattern[i] == '{' && i + 2 < pattern.size()) out += pattern[i + 1] == '0' ? first : second, i += 2;
            else out += pattern[i];
        }
        return out;
    }

#if LIB_INTL_ZONES
    using Item = data::ZoneItem;
    enum Name : uint8_t { LongStandard, LongDaylight, LongGeneric, ShortStandard, ShortDaylight, ShortGeneric }; // as ZONE_NAMES in make-intl.py
    static constexpr int64_t kHalfYear = int64_t{184} * 86400;

    std::string_view format(Item item, std::string_view usual) const {
        const std::string_view text = find(zones, _locale, static_cast<size_t>(item));
        return text.data() ? text : usual;
    }
    template <size_t N> static bool find_name(const char (&names)[N], std::string_view name, size_t& out) {
        return each_text(names, [&](size_t i, std::string_view known) { return known == name && (out = i, true); });
    }
    static std::string_view name_of(size_t zone) {
        std::string_view out;
        each_text(data::kZoneNames, [&](size_t i, std::string_view name) { return i == zone && (out = name, true); });
        return out;
    }
    int meta_of(int64_t utc) const { // -1 for none
        for (size_t i = data::kZones[_zone].periods; i < data::kZones[_zone + 1].periods; ++i) {
            const data::ZonePeriod& p = data::kZonePeriods[i];
            if ((p.from == INT32_MIN || utc >= int64_t{p.from} * 60) && (p.to == INT32_MAX || utc < int64_t{p.to} * 60)) return p.meta;
        }
        return -1;
    }
    std::string_view own(Name name) const { return find(zones, _locale, data::kZoneOfZone + data::kZoneForms * _zone + name); }
    std::string_view of_meta(int meta, Name name) const {
        return meta < 0 ? std::string_view() : find(zones, _locale, data::kZoneOfMetas + data::kZoneForms * static_cast<size_t>(meta) + name);
    }
    std::string_view specific(int64_t utc, const ZoneTime& now, bool wide) const {
        const Name name = static_cast<Name>((wide ? LongStandard : ShortStandard) + now.summer);
        const int        meta = meta_of(utc);
        std::string_view text = own(name);
        if (text.empty()) text = of_meta(meta, name);
        // CLDR has only the summer time of the British and Irish zones; their winter is that of Greenwich
        return text.empty() && !now.summer && now.offset == 0 && of_meta(meta, LongStandard).empty() ? of_meta(data::kZoneMetaGmt, name) : text;
    }

    static size_t reference(int meta, std::string_view region) { // the zone that stands for the others there; none is kNone
        size_t out = kNone;
        for (const data::ZoneOfMeta& z : data::kZoneOfMeta)
            if (z.meta == meta && (z.region == region || (!z.region[0] && out == kNone))) out = z.zone;
        return out;
    }
    std::string city() const {
        if (const std::string_view text = find(zones, _locale, data::kZoneOfCity + _zone); !text.empty()) return std::string(text);
        const std::string_view name = name_of(_zone);
        const size_t           slash = name.rfind('/');
        if (!data::kZones[_zone].region[0] || slash == name.npos) return {};
        std::string out(name.substr(slash + 1));
        for (char& c : out)
            if (c == '_') c = ' ';
        return out;
    }

    // ICU's TZGNCore (i18n/tzgnames.cpp): without summer and winter, else the place
    std::string generic(int64_t utc, const ZoneTime& now, bool wide, const ZoneClock& clock) const {
        const Name             name = wide ? LongGeneric : ShortGeneric;
        const std::string_view region = data::kZones[_zone].region;
        if (const std::string_view text = own(name); !text.empty()) return std::string(text);
        if (const int meta = meta_of(utc); meta >= 0) {
            const std::string_view text = of_meta(meta, name);
            bool                   changes = now.summer; // around this time
            for (int64_t t = -kHalfYear; !changes && t <= kHalfYear; t += kHalfYear / 8)
                if (ZoneTime then; clock(_name, utc + t, then)) changes = then.summer;
            if (!changes)
                if (const std::string_view standard = specific(utc, now, wide); !standard.empty() && standard != text) return std::string(standard);
            if (!text.empty()) {
                const size_t usual = reference(meta, region_of_locale());
                ZoneTime     there;
                if (usual == kNone || usual == _zone || !clock(name_of(usual), utc, there) || (there.offset == now.offset && there.summer == now.summer))
                    return std::string(text);
                std::string place = !region.empty() && reference(meta, region) == _zone ? std::string(region_name(_locale, region)) : city();
                if (place.empty()) place = name_of(_zone);
                return filled(format(Item::FallbackFormat, "{1} ({0})"), place, text);
            }
        }
        if (region.empty()) return {};
        return filled(format(Item::RegionFormat, "{0}"), data::kZones[_zone].primary ? std::string(region_name(_locale, region)) : city(), {});
    }
    std::string region_of_locale() const {
        Subtags tag = tag_of(_tag);
        if (tag.region.empty()) maximize(tag);
        return tag.region;
    }
#else
    enum class Item : uint8_t { GmtFormat, HourFormat };
    static std::string_view format(Item, std::string_view usual) { return usual; }
#endif
};

} // namespace intl

#endif
