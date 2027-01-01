// The parts of language tags: old names for them, and those that are meant where they are left out (UTS #35, part 1)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_SUBTAGS_H
#define LIB_INTL_SUBTAGS_H

#include "block.h"
#include "data/subtags.h"

#include <algorithm>
#include <string>
#include <string_view>
#include <vector>

namespace intl {

struct Subtags {
    std::string              language, script, region; // "" for what is not there; the language is then "und"
    std::vector<std::string> variants;
};

namespace data {

inline Area<1> subtags(kSubtagsPacked, kSubtagsBlocks);

// The rules are texts "key\2value" in the order of their bytes. The language of a likely one is left out if it is that of the key
inline size_t first_subtag(const Sheet& all, std::string_view key) { // that is not before `key`
    size_t lo = 0, hi = all.count();
    while (lo < hi) {
        const size_t mid = (lo + hi) / 2;
        if (all.text(mid) < key) lo = mid + 1;
        else hi = mid;
    }
    return lo;
}
inline bool begins(const Sheet& all, std::string_view key) {
    const size_t at = first_subtag(all, key);
    return at < all.count() && all.text(at).substr(0, key.size()) == key;
}
inline std::string_view rule(std::string key) { // without data() if there is none
    const Sheet& all = subtags.sheet(0);
    key += '\2';
    const size_t at = first_subtag(all, key);
    if (at == all.count() || all.text(at).substr(0, key.size()) != key) return {};
    return all.text(at).substr(key.size());
}

inline std::string_view part(std::string_view& tag) { // takes the next one
    const size_t end = std::min(tag.find('-'), tag.size());
    const std::string_view out = tag.substr(0, end);
    tag.remove_prefix(end < tag.size() ? end + 1 : end);
    return out;
}

} // namespace data

// Fills in the likely script and region. False if the language is not known
inline bool maximize(Subtags& tag) {
    const data::Sheet& all = data::subtags.sheet(0);
    const bool no_language = tag.language.empty() || tag.language == "und";
    const bool script = !tag.script.empty() && tag.script != "Zzzz", region = !tag.region.empty() && tag.region != "ZZ";
    const auto known = [&](const std::string& key) { return data::begins(all, key + '\2') || data::begins(all, key + '-'); };
    std::string key = "=" + (no_language ? "*" : tag.language);
    if (!known(key)) return false;
    bool own_script = script, own_region = region; // not one that the rules have seen
    std::string_view found = data::rule(key);
    for (const bool second : {false, true}) {
        if (found.data()) break;
        const std::string& given = second ? tag.region : tag.script;
        const bool there = (second ? region : script) && known(key + '-' + given);
        key += '-' + (there ? given : "*");
        if (there) (second ? own_region : own_script) = false;
        found = data::rule(key);
    }
    if (!found.data()) found = data::rule("=*-*-*");
    if (!found.data()) return false;
    const std::string_view language = data::part(found), likely = data::part(found), where = data::part(found);
    if (no_language) tag.language = language;
    if (!own_script) tag.script = likely;
    if (!own_region) tag.region = where;
    return true;
}

// The language, script and region of the name of a locale
inline Subtags tag_of(std::string_view name) {
    Subtags tag;
    for (size_t at = 0; at < name.size();) {
        const std::string_view part = name.substr(at, name.find('-', at) - at);
        if (at == 0) tag.language = part;
        else if (part.size() > 4 || (part.size() == 4 && part[0] <= '9')) tag.variants.emplace_back(part);
        else if (part.size() == 4) tag.script = part;
        else tag.region = part;
        at += part.size() + 1;
    }
    return tag;
}

// Leaves out what maximize() fills in again
inline void minimize(Subtags& tag) {
    Subtags most = tag;
    if (!maximize(most)) return;
    const Subtags tries[] = {{most.language, {}, {}, {}}, {most.language, {}, most.region, {}}, {most.language, most.script, {}, {}}};
    for (const Subtags& t : tries) {
        Subtags again = t;
        if (!maximize(again) || again.script != most.script || again.region != most.region) continue;
        tag.language = t.language;
        tag.script = t.script;
        tag.region = t.region;
        return;
    }
    tag = most;
}

// The new name of a value of an extension -u-, or the same: ca-islamicc is ca-islamic-civil
inline std::string_view canonical_value(std::string_view key, std::string_view value) {
    const std::string_view other = data::rule("u" + std::string(key) + '-' + std::string(value));
    return other.data() ? other : value;
}

// UTS #35, annex C, 5: replaces old names. All parts are written in their usual case
inline void canonicalize(Subtags& tag) {
    const auto lower = [](std::string s) {
        for (char& c : s)
            if (c >= 'A' && c <= 'Z') c = static_cast<char>(c + 32);
        return s;
    };
    // A rule with the language replaces what it names, and adds what is not there
    const auto replace = [&](std::string_view by) {
        const std::string_view language = data::part(by);
        if (language != "und") tag.language = language;
        while (!by.empty()) {
            const std::string_view more = data::part(by);
            if (more.size() == 4 && more[0] > '9') {
                if (tag.script.empty()) tag.script = more;
            } else if (more.size() < 4) {
                if (tag.region.empty()) tag.region = more;
            } else if (std::find(tag.variants.begin(), tag.variants.end(), more) == tag.variants.end()) {
                tag.variants.emplace_back(more);
            }
        }
    };
    for (size_t i = 0; i < tag.variants.size();) {
        std::string_view by = data::rule("l" + tag.language + '-' + tag.variants[i]);
        size_t taken = 1;
        if (!by.data() && i + 1 < tag.variants.size()) {
            by = data::rule("lund-" + tag.variants[i] + '-' + tag.variants[i + 1]);
            taken = by.data() ? 2 : 1;
        }
        if (!by.data()) by = data::rule("lund-" + tag.variants[i]);
        if (by.data()) {
            tag.variants.erase(tag.variants.begin() + static_cast<std::ptrdiff_t>(i), tag.variants.begin() + static_cast<std::ptrdiff_t>(i + taken));
            replace(by);
            i = 0;
            continue;
        }
        if (const std::string_view other = data::rule("v" + tag.variants[i]); other.data()) tag.variants[i] = other;
        ++i;
    }
    std::sort(tag.variants.begin(), tag.variants.end());
    tag.variants.erase(std::unique(tag.variants.begin(), tag.variants.end()), tag.variants.end());
    if (!tag.region.empty())
        if (const std::string_view by = data::rule("l" + tag.language + '-' + lower(tag.region)); by.data()) {
            tag.region.clear();
            replace(by);
        }
    if (const std::string_view by = data::rule("l" + tag.language); by.data()) replace(by);
    if (!tag.script.empty())
        if (const std::string_view other = data::rule("s" + tag.script); other.data()) tag.script = other;
    if (!tag.region.empty())
        if (std::string_view several = data::rule("r" + tag.region); several.data()) {
            // Of several the one where the language is likely, or the first
            Subtags likely{tag.language, tag.script, {}, {}};
            const bool sure = maximize(likely);
            std::string_view first;
            while (!several.empty()) {
                const size_t end = std::min(several.find(' '), several.size());
                const std::string_view one = several.substr(0, end);
                if (first.empty() || (sure && one == likely.region)) first = one;
                several.remove_prefix(end < several.size() ? end + 1 : end);
            }
            tag.region = first;
        }
}

} // namespace intl

#endif
