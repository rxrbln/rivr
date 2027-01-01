// Lists of texts, and times relative to now (ECMA-402 14 and 18, UTS #35, part 2, clause 11 and part 4, clause 3)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_PHRASE_H
#define LIB_INTL_PHRASE_H

#include "number.h"
#include "data/phrases.h"

#include <array>

namespace intl {

inline Area phrases(data::kPhrasesPacked, data::kPhrasesBlocks);

enum class ListType : uint8_t { And, Or, Unit };
inline constexpr const char* kListTypeNames[] = {"conjunction", "disjunction", "unit"};

class ListFormat {
public:
    ListFormat() = default;
    ListFormat(std::string_view name, Locale locale, ListType type, Width width) : _language(name.substr(0, name.find('-'))) {
        for (size_t i = 0; i < _patterns.size(); ++i)
            _patterns[i] = find(phrases, locale, (static_cast<size_t>(type) * std::size(kWidthNames) + static_cast<size_t>(width)) * _patterns.size() + i);
    }

    // Calls element(i) for each of `size` texts, text(i) gives it, and literal(t) for what stands between them
    template <class Text, class Element, class Literal> void format(size_t size, Text&& text, Element&& element, Literal&& literal) const {
        if (size == 0) return;
        // A pattern has all that came before for {0}: what stands before that is written first, the one of the last pattern before all
        for (size_t i = size; i-- > 1;) literal(between(size, i, text).before);
        element(size_t{0});
        for (size_t i = 1; i < size; ++i) {
            const Pattern p = between(size, i, text);
            literal(p.middle);
            element(i);
            literal(p.after);
        }
    }

private:
    enum Place : size_t { Two, Start, Middle, End };
    struct Pattern {
        std::string_view before, middle, after;
    };
    std::array<std::string_view, 4> _patterns;
    std::string                     _language;

    // The pattern that adds the text i, which can depend on its sound or letters
    template <class Text> Pattern between(size_t size, size_t i, Text&& text) const {
        const std::string_view all = _patterns[size == 2 ? Two : i == 1 ? Start : i + 1 == size ? End : Middle];
        const size_t           one = all.find("{0}"), two = all.find("{1}");
        if (one == all.npos || two == all.npos || two < one) return {{}, ", ", {}};
        Pattern out{all.substr(0, one), all.substr(one + 3, two - one - 3), all.substr(two + 3)};
        if (_language == "es" && out.middle == " y " && sounds_as_i(text(i))) out.middle = " e ";
        else if (_language == "es" && out.middle == " o " && sounds_as_o(text(i))) out.middle = " u ";
        else if (_language == "he" && out.middle == " ו" && !is_hebrew(text(i))) out.middle = " ו-";
        return out;
    }
    static char letter(std::string_view text, size_t i) { return i < text.size() ? static_cast<char>(text[i] >= 'A' && text[i] <= 'Z' ? text[i] + 32 : text[i]) : '\0'; }
    static bool sounds_as_i(std::string_view text) {
        return letter(text, 0) == 'i' || (letter(text, 0) == 'h' && letter(text, 1) == 'i' && letter(text, 2) != 'a' && letter(text, 2) != 'e');
    }
    static bool sounds_as_o(std::string_view text) {
        return letter(text, 0) == 'o' || letter(text, 0) == '8' || (letter(text, 0) == 'h' && letter(text, 1) == 'o') ||
               (text.substr(0, 2) == "11" && (text.size() == 2 || text[2] == ' '));
    }
    static bool is_hebrew(std::string_view text) {
        if (text.empty()) return false;
        const char*    p = text.data();
        const uint32_t c = utf8::take(p, text.data() + text.size());
        return (c >= 0x591 && c <= 0x5F4) || (c >= 0xFB1D && c <= 0xFB4F);
    }
};

// The number of a unit such as "day" or "days"
inline size_t find_relative_unit(std::string_view name) {
    size_t out = kNone;
    each_text(data::kRelativeUnits, [&](size_t i, std::string_view known) {
        if (name.substr(0, known.size()) == known && (name.size() == known.size() || name.substr(known.size()) == "s")) out = i;
        return out != kNone;
    });
    return out;
}

class RelativeFormat {
public:
    RelativeFormat() = default;
    RelativeFormat(std::string_view name, Locale locale, Width width, bool words, size_t system) : _locale(locale), _width(width), _words(words) {
        NumberOptions options;
        options.system = system;
        _number = NumberFormat(name, locale, options);
    }
    Width  width() const { return _width; }
    bool   words() const { return _words; }
    size_t system() const { return _number.system; }

    void format(double value, size_t unit, Parts& out) const {
        constexpr int    kMostWords = 2;
        constexpr size_t kItems = 3; // the words, the past, the future
        const size_t     key = data::kPhraseOfTime + (unit * std::size(kWidthNames) + static_cast<size_t>(_width)) * kItems;
        if (_words && std::fabs(value) <= kMostWords && std::trunc(value) == value)
            if (const std::string_view word = data::one_of(find(phrases, _locale, key), static_cast<size_t>(static_cast<int>(value) + kMostWords)); !word.empty())
                return out.add(Part::Literal, word);
        const Decimal          number(std::fabs(value));
        const std::string_view texts = find(phrases, _locale, key + (std::signbit(value) ? 1 : 2));
        const std::string_view text = data::form(texts, _number.plural_of(number, {}));
        const size_t           at = text.find("{0}");
        out.add(Part::Literal, text.substr(0, at));
        if (at == text.npos) return;
        out.unit = static_cast<int8_t>(unit);
        _number.format(number, out);
        out.unit = -1;
        out.add(Part::Literal, text.substr(at + 3));
    }

private:
    Locale       _locale = kRoot;
    Width        _width = Width::Long;
    bool         _words = false;
    NumberFormat _number;
};

} // namespace intl

#endif
