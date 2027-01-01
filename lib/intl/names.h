// Names of languages, regions, scripts, currencies, calendars and the fields of a date (ECMA-402 12, UTS #35, part 2, clause 2)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_NAMES_H
#define LIB_INTL_NAMES_H

#include "phrase.h"
#include "subtags.h"
#include "zone.h"
#if LIB_INTL_LANGUAGES
#include "data/languages.h"
#endif

namespace intl {

#if LIB_INTL_LANGUAGES
inline Area languages(data::kLanguagesPacked, data::kLanguagesBlocks);
#endif

enum class NameType : uint8_t { Language, Region, Script, Currency, Calendar, DateTimeField };
inline constexpr const char* kNameTypeNames[] = {"language", "region", "script", "currency", "calendar", "dateTimeField"};

class DisplayNames {
public:
    DisplayNames() = default;
    DisplayNames(Locale locale, NameType type, Width width, bool dialects) : _locale(locale), _type(type), _width(width), _dialects(dialects) {}

    NameType type() const { return _type; }
    Width    width() const { return _width; }
    bool     dialects() const { return _dialects; }

    // The name of a code in its usual case; empty if there is none
    std::string of(std::string_view code) const {
        switch (_type) {
        case NameType::Language: return language(code);
        case NameType::Region: return std::string(region(code));
        case NameType::Script: return std::string(script(code));
        case NameType::Currency: return std::string(currency(code));
        case NameType::Calendar: return std::string(named('C', code));
        case NameType::DateTimeField: return std::string(field(code));
        }
        return {};
    }

private:
    Locale   _locale = kRoot;
    NameType _type = NameType::Language;
    Width    _width = Width::Long;
    bool     _dialects = true;

    std::string_view named(char kind, std::string_view code) const {
        std::string_view out;
#if LIB_INTL_LANGUAGES
        each_text(data::kNamedCodes, [&](size_t i, std::string_view known) {
            if (known[0] != kind || known.substr(1) != code) return false;
            out = find(languages, _locale, i);
            return true;
        });
#else
        (void)kind, (void)code;
#endif
        return out;
    }
    std::string_view shorter(char kind, char kind_of_short, std::string_view code) const {
        const std::string_view name = _width == Width::Long ? std::string_view() : named(kind_of_short, code);
        return name.empty() ? named(kind, code) : name;
    }
    std::string_view script(std::string_view code) const { return shorter('S', 't', code); }
    std::string_view region(std::string_view code) const {
        std::string_view out;
#if LIB_INTL_REGIONS
        each_text(data::kRegions, [&](size_t i, std::string_view known) {
            if (known != code) return false;
            if (_width != Width::Long) out = find(regions, _locale, 2 * i + 1);
            if (out.empty()) out = find(regions, _locale, 2 * i);
            return true;
        });
#else
        (void)code;
#endif
        return out;
    }
    std::string_view currency(std::string_view code) const { // the same for each width, as in Chromium
#if LIB_INTL_CURRENCIES
        const size_t i = find_currency(code);
        if (i == kNone) return {};
        const std::string_view texts = find(currencies, _locale, 1 + i), title = data::one_of(texts, 1);
        return title.empty() ? texts : title; // without \2 if the forms are all as the title
#else
        (void)code;
        return {};
#endif
    }
    std::string_view field(std::string_view code) const {
        std::string_view out;
        each_text(data::kDateFields, [&](size_t i, std::string_view known) {
            if (known == code) out = find(phrases, _locale, data::kPhraseOfField + i * std::size(kWidthNames) + static_cast<size_t>(_width));
            return known == code;
        });
        return out;
    }

    // "Serbian (Latin, Serbia)", or with a name of its own "American English"
    std::string language(std::string_view code) const {
        Subtags tag = tag_of(code);
        const auto with = [&](const std::string& script, const std::string& region) {
            return shorter('L', 's', tag.language + (script.empty() ? "" : "-" + script) + (region.empty() ? "" : "-" + region));
        };
        std::string_view name;
        if (_dialects) {
            if (!tag.script.empty() && !tag.region.empty() && !(name = with(tag.script, tag.region)).empty()) tag.script.clear(), tag.region.clear();
            else if (!tag.script.empty() && !(name = with(tag.script, {})).empty()) tag.script.clear();
            else if (!tag.region.empty() && !(name = with({}, tag.region)).empty()) tag.region.clear();
        }
        if (name.empty()) name = with({}, {});
        if (name.empty()) return {};
        std::string more;
        const auto  add = [&](std::string_view text, std::string_view instead) {
            const std::string part = bracketed(text.empty() ? instead : text);
            more = more.empty() ? part : joined("Pseparator", "{0}, {1}", more, part);
        };
        if (!tag.script.empty()) add(script(tag.script), tag.script);
        if (!tag.region.empty()) add(region(tag.region), tag.region);
        for (const std::string& variant : tag.variants) {
            std::string upper = variant;
            for (char& c : upper)
                if (c >= 'a' && c <= 'z') c = static_cast<char>(c - 32);
            add(named('V', upper), upper);
        }
        return more.empty() ? std::string(name) : joined("Ppattern", "{0} ({1})", bracketed(name), more);
    }
    // Parentheses become brackets where they would stand in others
    static std::string bracketed(std::string_view text) {
        static constexpr const char* kPairs[][2] = {{"(", "["}, {")", "]"}, {"（", "［"}, {"）", "］"}};
        std::string out(text);
        for (const auto& [from, to] : kPairs)
            for (size_t at = 0; (at = out.find(from, at)) != out.npos; at += std::string_view(to).size()) out.replace(at, std::string_view(from).size(), to);
        return out;
    }
    std::string joined(std::string_view pattern, std::string_view usual, std::string_view a, std::string_view b) const {
        std::string_view own = named(pattern[0], pattern.substr(1));
        if (own.empty()) own = usual;
        std::string out;
        for (size_t at = 0; at < own.size();) {
            if (own.substr(at, 3) == "{0}" || own.substr(at, 3) == "{1}") out += own[at + 1] == '0' ? a : b, at += 3;
            else out += own[at++];
        }
        return out;
    }
};

} // namespace intl

#endif
