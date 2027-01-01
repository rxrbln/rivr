// Numbers, percentages, currencies and units as the locales write them (UTS #35, part 3; ECMA-402, clause 16)
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_NUMBER_H
#define LIB_INTL_NUMBER_H

#include "../unicode/properties.h"
#include "../unicode/utf8.h"
#include "decimal.h"
#include "locale.h"
#include "plural.h"

#include <iterator>
#include <string>
#include <string_view>
#include <vector>

namespace intl {

enum class Part : uint8_t {
    Literal, Integer, Group, Decimal, Fraction, MinusSign, PlusSign, PercentSign, Currency, Unit, Compact, ExponentSeparator, ExponentMinusSign,
    ExponentInteger, Infinity, Nan, ApproximatelySign, Era, Year, RelatedYear, YearName, Month, Weekday, Day, DayPeriod, Hour, Minute, Second,
    FractionalSecond, ZoneName, Element
};
inline constexpr const char* kPartNames[] = {"literal", "integer", "group", "decimal", "fraction", "minusSign", "plusSign", "percentSign", "currency", "unit", "compact",
                                             "exponentSeparator", "exponentMinusSign", "exponentInteger", "infinity", "nan", "approximatelySign",
                                             "era", "year", "relatedYear", "yearName", "month", "weekday", "day", "dayPeriod", "hour", "minute", "second",
                                             "fractionalSecond", "timeZoneName", "element"};
enum class Source : uint8_t { Shared, Start, End }; // of a range

// A text, and if it is asked for what each part of it is
struct Parts {
    struct Entry {
        Part   part;
        Source source;
        int8_t unit; // of the number that it belongs to, if a format has several; -1 for none
        size_t end;
    };
    std::string        text;
    std::vector<Entry> list;
    Source             source = Source::Shared;
    int8_t             unit = -1;
    bool               wanted = true;

    explicit Parts(bool with_list) : wanted(with_list) {}
    void add(Part part, std::string_view more) {
        if (more.empty()) return;
        if (!wanted || part == Part::Literal || part == Part::Group || part >= Part::Era) return put(part, more);
        // Spaces and direction marks at the ends of a sign or a name are no part of it, as in ICU
        const char *p = more.data(), *end = p + more.size(), *from = p;
        while (from < end && blank(utf8::take(p, end))) from = p;
        const size_t before = static_cast<size_t>(from - more.data());
        size_t       upto = more.size();
        while (upto > before) {
            const size_t at = utf8::last_start(more.data(), upto);
            p = more.data() + at;
            if (!blank(utf8::take(p, end))) break;
            upto = at;
        }
        put(Part::Literal, more.substr(0, before));
        put(part, more.substr(before, upto - before));
        put(Part::Literal, more.substr(upto));
    }
    static bool blank(uint32_t c) { // white space, and what has the property Bidi_Control
        return c == '\t' || c == 0x61C || c == 0x200E || c == 0x200F || (c >= 0x202A && c <= 0x202E) || (c >= 0x2066 && c <= 0x2069) ||
               utf8::category(c) == utf8::Category::Zs;
    }
    void add(const Parts& other) {
        if (!wanted) text += other.text;
        size_t at = 0;
        const int8_t own = unit;
        for (const Entry& e : other.list) {
            unit = e.unit;
            put(e.part, std::string_view(other.text).substr(at, e.end - at));
            at = e.end;
        }
        unit = own;
    }

private:
    void put(Part part, std::string_view more) {
        if (more.empty()) return;
        text += more;
        if (!wanted) return;
        if (!list.empty() && list.back().source == source && list.back().unit == unit && list.back().part == part && part == Part::Literal) list.back().end = text.size();
        else list.push_back({part, source, unit, text.size()});
    }
};

enum class Style : uint8_t { Decimal, Percent, Currency, Unit };
enum class Notation : uint8_t { Standard, Scientific, Engineering, Compact };
enum class Width : uint8_t { Long, Short, Narrow };
enum class CurrencyDisplay : uint8_t { Symbol, NarrowSymbol, Code, Name };
enum class Sign : uint8_t { Auto, Always, Never, ExceptZero, Negative };
enum class Grouping : uint8_t { Never, Auto, Always, Min2 };
inline constexpr const char* kStyleNames[] = {"decimal", "percent", "currency", "unit"};
inline constexpr const char* kNotationNames[] = {"standard", "scientific", "engineering", "compact"};
inline constexpr const char* kWidthNames[] = {"long", "short", "narrow"};
inline constexpr const char* kCurrencyDisplayNames[] = {"symbol", "narrowSymbol", "code", "name"};
inline constexpr const char* kSignNames[] = {"auto", "always", "never", "exceptZero", "negative"};
inline constexpr const char* kGroupingNames[] = {"false", "auto", "always", "min2"};

inline constexpr size_t kNone = ~size_t{0};

// --- Names of systems, currencies and units ---

inline size_t find_system(std::string_view name) {
    for (size_t i = 0; i < std::size(data::kSystems); ++i)
        if (name == data::kSystems[i].name) return i;
    return kNone;
}
inline size_t default_system(Locale locale) {
    const size_t found = find_system(find(numbers, locale, data::kNumberDefaultSystem));
    return found == kNone ? 0 : found;
}

// The number of a currency by its code of three capital letters
constexpr size_t find_currency(std::string_view code) {
    constexpr size_t kCode = 3;
    size_t lo = 0, hi = (std::size(data::kCurrencies) - 1) / kCode;
    while (lo < hi && code.size() == kCode) {
        const size_t mid = (lo + hi) / 2;
        const int order = code.compare(std::string_view(data::kCurrencies + mid * kCode, kCode));
        if (order == 0) return mid;
        if (order > 0) lo = mid + 1;
        else hi = mid;
    }
    return kNone;
}
constexpr int currency_digits(std::string_view code) { // behind the point
    const size_t found = find_currency(code);
    return found == kNone ? 2 : data::kCurrencyDigits[found] - '0';
}

// A unit as in "kilometer-per-hour": the number of a text for all of it, or those of its two parts
struct UnitName {
    size_t unit = kNone, per = kNone;
    explicit operator bool() const { return unit != kNone; }
};
inline UnitName find_unit(std::string_view name) {
    const auto known = [](std::string_view wanted, bool simple) {
        size_t out = kNone;
        each_text(data::kUnits, [&](size_t i, std::string_view text) {
            if (simple && i >= data::kSimpleUnits) return true;
            if (text == wanted) out = i;
            return out != kNone;
        });
        return out;
    };
    const size_t at = name.find("-per-");
    if (at == name.npos) return {known(name, true), kNone};
    UnitName out{known(name.substr(0, at), true), known(name.substr(at + 5), true)};
    if (out.unit == kNone || out.per == kNone) return {};
    const size_t whole = known(name, false);
    return whole == kNone ? out : UnitName{whole, kNone};
}

namespace data {

// The one of several texts with \2 between them; without data() if there are not so many
constexpr std::string_view one_of(std::string_view texts, size_t index) {
    for (;; --index) {
        const size_t end = texts.find('\2');
        if (index == 0) return texts.substr(0, end);
        if (end == texts.npos) return {};
        texts.remove_prefix(end + 1);
    }
}
// Of a text with its plural forms the one that fits; '=' is the one for just 1
constexpr bool form(std::string_view texts, char sign, std::string_view& out) {
    for (size_t at = texts.find('\1'); at != texts.npos;) {
        const size_t end = texts.find('\1', at + 1);
        if (texts[at + 1] == sign) {
            out = texts.substr(at + 2, end == texts.npos ? end : end - at - 2);
            return true;
        }
        at = end;
    }
    return false;
}
constexpr std::string_view form(std::string_view texts, Plural plural) {
    std::string_view out;
    return form(texts, static_cast<char>('0' + static_cast<int>(plural)), out) ? out : texts.substr(0, texts.find('\1'));
}

// The next character of a pattern; `quoted` if it stands for itself
constexpr bool next(std::string_view pattern, size_t& at, bool& inside, bool& quoted, std::string_view& out) {
    while (at < pattern.size() && pattern[at] == '\'') {
        if (at + 1 < pattern.size() && pattern[at + 1] == '\'') {
            out = pattern.substr(at + 1, 1);
            at += 2;
            return quoted = true;
        }
        inside = !inside;
        ++at;
    }
    if (at >= pattern.size()) return false;
    const char *const from = pattern.data() + at, *p = from;
    utf8::take(p, pattern.data() + pattern.size());
    out = pattern.substr(at, static_cast<size_t>(p - from));
    at += out.size();
    quoted = inside;
    return true;
}

} // namespace data

// "¤#,##0.00;(¤#,##0.00)": what stands around the number, and how its digits are grouped
struct NumberPattern {
    struct Affixes {
        std::string_view before, after;
    };
    Affixes positive, negative;
    bool    has_negative = false;
    uint8_t zeros = 0, primary = 0, secondary = 0; // digits in the last group and those before it; 0 without groups

    NumberPattern() = default;
    explicit NumberPattern(std::string_view pattern) {
        size_t at = 0;
        positive = affixes(pattern, at, true);
        has_negative = at < pattern.size();
        if (has_negative) negative = affixes(pattern, ++at, false);
    }

private:
    Affixes affixes(std::string_view pattern, size_t& at, bool first) {
        const size_t from = at;
        size_t begin = kNone, end = from;
        bool inside = false, quoted = false, fraction = false;
        int group = -1, last = 0;
        std::string_view c;
        while (at < pattern.size() && (inside || pattern[at] != ';')) {
            const size_t here = at;
            if (!data::next(pattern, at, inside, quoted, c)) break;
            if (quoted || (c != "#" && c != "0" && c != "," && c != ".")) continue;
            if (begin == kNone) begin = here;
            end = at;
            if (!first) continue;
            fraction |= c == ".";
            if (fraction) continue;
            if (c == ",") {
                last = group;
                group = 0;
            } else {
                zeros = static_cast<uint8_t>(zeros + (c == "0"));
                group += group >= 0;
            }
        }
        if (begin == kNone) begin = end = at;
        if (group > 0) {
            primary = static_cast<uint8_t>(group);
            secondary = last > 0 ? static_cast<uint8_t>(last) : primary;
        }
        return {pattern.substr(from, begin - from), pattern.substr(end, at - end)};
    }
};

struct NumberOptions : Digits {
    Style           style = Style::Decimal;
    Notation        notation = Notation::Standard;
    Width           compact_width = Width::Short, unit_width = Width::Short;
    CurrencyDisplay currency_display = CurrencyDisplay::Symbol;
    Sign            sign = Sign::Auto;
    Grouping        grouping = Grouping::Auto;
    bool            accounting = false;
    std::string     currency; // three capital letters
    UnitName        unit;
    size_t          system = 0; // in data::kSystems

    auto all() const {
        return std::tie(style, notation, compact_width, unit_width, currency_display, sign, grouping, accounting, currency, unit.unit, unit.per, system);
    }
    friend bool operator==(const NumberOptions& a, const NumberOptions& b) {
        return static_cast<const Digits&>(a) == static_cast<const Digits&>(b) && a.all() == b.all();
    }
};

// Looks all texts up once. They stay valid until the program ends
class NumberFormat : public NumberOptions {
public:
    NumberFormat() = default;
    NumberFormat(std::string_view name, Locale locale, const NumberOptions& options) : NumberOptions(options), _name(name), _locale(locale) {
        using Item = data::NumberItem;
        _digits = data::kSystems[system].digits;
        _digit_size = std::string_view(_digits).size() / 10;
        _rules = cardinal_rules(name);
        _decimal = item(Item::Decimal);
        _group = item(Item::Group);
        _minus = item(Item::MinusSign);
        _plus = item(Item::PlusSign);
        const bool named = style == Style::Currency && currency_display == CurrencyDisplay::Name, compact = notation == Notation::Compact;
        Item pattern = Item::DecimalFormat, list = compact_width == Width::Long ? Item::LongDecimal : Item::ShortDecimal;
        if (style == Style::Currency) {
            if (const std::string_view own = item(Item::CurrencyDecimal); own.data()) _decimal = own;
            if (const std::string_view own = item(Item::CurrencyGroup); own.data()) _group = own;
            const size_t code = find_currency(currency);
            if (!named) {
                if (currency_display != CurrencyDisplay::Code) _symbol = sign_of(code);
                pattern = accounting ? Item::AccountingFormat : Item::CurrencyFormat;
                list = Item::ShortCurrency;
            }
#if LIB_INTL_CURRENCIES
            else {
                _outer = find(currencies, locale, 0);
                if (code != kNone) _name_of = find(currencies, locale, 1 + code);
                if (_name_of.data()) _name_of = data::one_of(_name_of, 0);
            }
#endif
        } else if (style == Style::Percent && !compact) {
            pattern = Item::PercentFormat;
            _percent = item(Item::PercentSign);
        } else if (style == Style::Percent) {
            unit = find_unit("percent");
            unit_width = Width::Short;
        }
#if LIB_INTL_UNITS
        if (unit && (style == Style::Unit || style == Style::Percent)) {
            _outer = unit_text(unit.unit);
            if (unit.per != kNone) {
                const std::string_view per = unit_text(unit.per);
                _per = data::one_of(per, 1);
                if (!_per.data()) {
                    _per = find(units, _locale, static_cast<size_t>(unit_width));
                    _per_one = data::form(data::one_of(per, 0), Plural::One);
                }
            }
        }
#endif
        _pattern = NumberPattern(item(pattern));
        if (compact) {
            _compact = item(list);
            if (!_compact.data() && list == Item::LongDecimal) _compact = item(Item::ShortDecimal);
        }
        const std::string_view least = find(numbers, locale, data::kNumberMinimumGrouping);
        _least = grouping == Grouping::Always ? 1 : least.empty() ? 1 : static_cast<size_t>(least[0] - '0');
        if (grouping == Grouping::Min2 && _least < 2) _least = 2;
        if (grouping == Grouping::Never) _pattern.primary = 0;
        else if (grouping == Grouping::Always && !_pattern.primary) _pattern.primary = _pattern.secondary = 3;
    }

    const std::string&   name() const { return _name; }
    const NumberOptions& options() const { return *this; }

    void format(Decimal number, Parts& out) const {
        const Written n = written(std::move(number));
        outer(n.plural, true, out);
        if (n.kind == Decimal::Kind::Finite && !has_number(n.plural)) return;
        middle(n, true, out);
        core(n, out);
        middle(n, false, out);
        outer(n.plural, false, out);
    }

    // The plural form that the number has as it is written
    Plural plural_of(Decimal number, std::string_view rules) const {
        const Written n = written(std::move(number), rules);
        return n.plural;
    }
    Plural plural_of_range(Decimal from, Decimal to) const { return plural_range(_name, plural_of(std::move(from), _rules), plural_of(std::move(to), _rules)); }

    void format_range(Decimal from, Decimal to, Parts& out) const {
        Written a = written(std::move(from)), b = written(std::move(to));
        Parts first(out.wanted), second(out.wanted);
        const auto whole = [&](const Written& n, Parts& p) {
            middle(n, true, p);
            core(n, p);
            middle(n, false, p);
        };
        whole(a, first);
        whole(b, second);
        if (first.text == second.text) {
            a.approximately = true;
            outer(a.plural, true, out);
            whole(a, out);
            outer(a.plural, false, out);
            return;
        }
        // What stands around both is written once, if it is more than one character
        Parts before[2] = {Parts(out.wanted), Parts(out.wanted)}, after[2] = {Parts(out.wanted), Parts(out.wanted)};
        for (const bool second_one : {false, true}) {
            middle(second_one ? b : a, true, before[second_one]);
            middle(second_one ? b : a, false, after[second_one]);
        }
        const std::string around = before[0].text + after[0].text;
        const bool once = before[0].text == before[1].text && after[0].text == after[1].text && characters(around) > 1;
        const bool spaces = (!once && !around.empty()) || notation == Notation::Scientific || notation == Notation::Engineering;
        Plural plural = plural_range(_name, a.plural, b.plural);
        if (!has_number(plural)) plural = Plural::Other;
        std::string_view range = item(data::NumberItem::Range);
        if (!range.data()) range = "{0}–{1}";
        const size_t one = range.find("{0}"), two = range.find("{1}");
        std::string between(two == range.npos || one == range.npos ? "–" : range.substr(one + 3, two - one - 3));
        if (spaces && between.front() != ' ') between.insert(0, 1, ' ');
        if (spaces && between.back() != ' ') between += ' ';
        outer(plural, true, out);
        if (once) out.add(before[0]);
        out.source = Source::Start;
        if (once) core(a, out);
        else out.add(first);
        out.source = Source::Shared;
        out.add(Part::Literal, between);
        out.source = Source::End;
        if (once) core(b, out);
        else out.add(second);
        out.source = Source::Shared;
        if (once) out.add(after[0]);
        outer(plural, false, out);
    }

    std::string_view digits_text(size_t digit) const { return {_digits + digit * _digit_size, _digit_size}; }

private:
    std::string      _name;
    Locale           _locale = kRoot;
    const char*      _digits = data::kSystems[0].digits;
    size_t           _digit_size = 1, _least = 1;
    std::string_view _rules, _decimal, _group, _minus, _plus, _percent, _symbol, _name_of, _outer, _per, _per_one, _compact;
    NumberPattern    _pattern;

    // A number that is ready to be written
    struct Written {
        std::string      integer, fraction;
        int64_t          exponent = 0;
        std::string_view compact; // the pattern of its power, if there is one
        Plural           plural = Plural::Other;
        Decimal::Kind    kind = Decimal::Kind::Finite;
        int              sign = 0; // that is shown
        bool             approximately = false, alone = false; // alone: a word that needs no digits, "mille"
    };

    std::string_view item(data::NumberItem i) const {
        const size_t at = data::kNumberOfSystem + static_cast<size_t>(i);
        if (system > 0 && system < data::kSystemsWithData)
            if (const std::string_view own = find(numbers, _locale, at + system * data::kNumberItems); own.data()) return own;
        return find(numbers, _locale, at);
    }
    // No view may be of `currency`: the format can be moved
    std::string_view or_code(std::string_view text) const { return text.data() ? text : std::string_view(currency); }
    std::string_view sign_of(size_t code) const {
        if (code == kNone) return {};
        const size_t at = data::kNumberOfCurrency + 2 * code;
        if (currency_display == CurrencyDisplay::NarrowSymbol)
            if (const std::string_view narrow = find(numbers, _locale, at + 1); narrow.data()) return narrow;
        return find(numbers, _locale, at);
    }
#if LIB_INTL_UNITS
    std::string_view unit_text(size_t index) const { return find(units, _locale, 3 + 3 * index + static_cast<size_t>(unit_width)); }
#endif

    static uint32_t edge(std::string_view text, bool last) { // its last or first character
        if (text.empty()) return ' ';
        const char *p = text.data() + (last ? utf8::last_start(text.data(), text.size()) : 0), *const end = text.data() + text.size();
        return utf8::take(p, end);
    }
    static size_t characters(std::string_view text) {
        size_t n = 0;
        for (const char c : text) n += !utf8::is_tail(c);
        return n;
    }

    // The pattern for 10^power and the exponent that it takes away. "0" is none
    std::string_view compact_pattern(int64_t power, int64_t& exponent) const {
        constexpr int64_t kFirst = 3; // the lists begin with 1000
        exponent = 0;
        if (power < kFirst || _compact.empty()) return {};
        const int64_t most = kFirst + static_cast<int64_t>(std::count(_compact.begin(), _compact.end(), '\2'));
        power = std::min(power, most);
        const std::string_view texts = data::one_of(_compact, static_cast<size_t>(power - kFirst)), other = data::form(texts, Plural::Other);
        if (other == "0") return {};
        exponent = power - std::max<int64_t>(NumberPattern(other).zeros, 1) + 1;
        return texts;
    }

    Written written(Decimal number, std::string_view rules = {}) const {
        Written out;
        out.kind = number.kind;
        const bool negative = number.negative;
        bool zero = number.kind == Decimal::Kind::Nan;
        if (number.kind == Decimal::Kind::Finite) {
            if (style == Style::Percent && !number.is_zero()) number.point += 2;
            const auto scaled = [&](int64_t power) { // what is shown of the number
                out.exponent = 0;
                if (notation == Notation::Compact) out.compact = compact_pattern(power, out.exponent);
                else if (notation == Notation::Scientific) out.exponent = power;
                else if (notation == Notation::Engineering) out.exponent = (power - (power < 0 ? 2 : 0)) / 3 * 3;
                Decimal shown = number;
                if (!shown.is_zero()) shown.point -= out.exponent;
                return shown;
            };
            const int64_t power = number.magnitude();
            Decimal shown = scaled(power);
            int64_t least = apply(shown);
            // Rounded up to one digit more it can have another exponent
            if (notation != Notation::Standard && !shown.is_zero() && shown.magnitude() + out.exponent > power) {
                shown = scaled(power + 1);
                least = apply(shown);
            }
            zero = shown.is_zero();
            out.integer = shown.integer();
            out.fraction = shown.fraction(least);
            const size_t exponent = notation == Notation::Compact ? static_cast<size_t>(out.exponent) : 0;
            out.plural = plural(rules.data() ? rules : _rules, Operands(out.integer, out.fraction, exponent));
            if (out.compact.data()) {
                std::string_view own;
                const bool one = out.integer == "1" && out.fraction.empty() && data::form(out.compact, '=', own);
                out.compact = one ? own : data::form(out.compact, plural(_rules, Operands(out.integer, out.fraction)));
                out.alone = NumberPattern(out.compact).zeros == 0;
            }
            if (static_cast<int>(out.integer.size()) < min_integer) out.integer.insert(0, static_cast<size_t>(min_integer) - out.integer.size(), '0');
        }
        switch (sign) {
        case Sign::Auto: out.sign = negative ? -1 : 0; break;
        case Sign::Always: out.sign = negative ? -1 : 1; break;
        case Sign::Never: break;
        case Sign::ExceptZero: out.sign = zero ? 0 : negative ? -1 : 1; break;
        case Sign::Negative: out.sign = negative && !zero ? -1 : 0; break;
        }
        return out;
    }

    void digits_to(Parts& out, Part part, std::string_view ascii) const {
        if (_digits[0] == '0') return out.add(part, ascii);
        std::string text;
        for (const char c : ascii) text += digits_text(static_cast<size_t>(c - '0'));
        out.add(part, text);
    }

    // The digits with their exponent
    void core(const Written& n, Parts& out) const {
        if (n.alone) return;
        if (n.kind != Decimal::Kind::Finite) {
            const bool nan = n.kind == Decimal::Kind::Nan;
            return out.add(nan ? Part::Nan : Part::Infinity, item(nan ? data::NumberItem::Nan : data::NumberItem::Infinity));
        }
        const size_t size = n.integer.size(), primary = _pattern.primary, secondary = _pattern.secondary;
        size_t at = 0;
        if (primary && size >= primary + _least) {
            size_t end = (size - primary) % secondary;
            if (end == 0) end = secondary;
            for (; at < size - primary; at = end, end += secondary) {
                digits_to(out, Part::Integer, std::string_view(n.integer).substr(at, end - at));
                out.add(Part::Group, _group);
            }
        }
        digits_to(out, Part::Integer, std::string_view(n.integer).substr(at));
        if (!n.fraction.empty()) {
            out.add(Part::Decimal, _decimal);
            digits_to(out, Part::Fraction, n.fraction);
        }
        if (notation == Notation::Scientific || notation == Notation::Engineering) {
            out.add(Part::ExponentSeparator, item(data::NumberItem::Exponential));
            if (n.exponent < 0) out.add(Part::ExponentMinusSign, _minus);
            digits_to(out, Part::ExponentInteger, std::to_string(n.exponent < 0 ? -n.exponent : n.exponent));
        }
    }

    // What the pattern has before or behind the number, with the sign and the currency
    void middle(const Written& n, bool before, Parts& out) const {
        const NumberPattern pattern = n.compact.data() ? NumberPattern(n.compact) : _pattern;
        const bool minus_there = pattern.has_negative && pattern.negative.before.find('-') != std::string_view::npos;
        const bool as_negative = pattern.has_negative && (n.sign < 0 || (minus_there && (n.sign > 0 || n.approximately)));
        const NumberPattern::Affixes& affixes = as_negative ? pattern.negative : pattern.positive;
        const auto signs = [&] {
            if (n.approximately) out.add(Part::ApproximatelySign, item(data::NumberItem::ApproximatelySign));
            if (n.sign) out.add(n.sign < 0 ? Part::MinusSign : Part::PlusSign, n.sign < 0 ? _minus : _plus);
        };
        if (before && !as_negative) signs();
        const std::string_view text = before ? affixes.before : affixes.after;
        const Part kind = n.compact.data() ? Part::Compact : Part::Literal;
        bool inside = false, quoted = false;
        std::string plain;
        const auto flush = [&] {
            out.add(kind, plain);
            plain.clear();
        };
        std::string_view c;
        for (size_t at = 0; data::next(text, at, inside, quoted, c);) {
            if (quoted || (c != "¤" && c != "-" && c != "+" && c != "%")) {
                plain += c;
                continue;
            }
            const bool first = at == c.size();
            flush();
            if (c == "-") {
                signs();
            } else if (c == "+") {
                out.add(Part::PlusSign, _plus);
            } else if (c == "%") {
                out.add(Part::PercentSign, _percent);
            } else {
                // UTS #35, currencySpacing: a space between a digit and what is no sign itself
                const bool beside = before ? at == text.size() : first, space = beside && needs_space(edge(or_code(_symbol), before)) && n.kind == Decimal::Kind::Finite;
                if (space && !before) out.add(Part::Literal, "\u00a0");
                out.add(Part::Currency, or_code(_symbol));
                if (space && before) out.add(Part::Literal, "\u00a0");
            }
        }
        flush();
    }
    static bool needs_space(uint32_t c) {
        using C = utf8::Category;
        const C k = utf8::category(c);
        return k != C::Sc && k != C::Sk && k != C::Sm && k != C::So && k != C::Zs && k != C::Zl && k != C::Zp;
    }

    // Some languages have a word for one or two of a unit, without a number
    bool has_number(Plural plural) const { return _outer.empty() || data::form(data::one_of(_outer, 0), plural).find("{0}") != std::string_view::npos; }

    // What an outer pattern such as "{0} km" or "{0} {1}" has before or behind the number
    void outer(Plural plural, bool before, Parts& out) const {
        if (_outer.empty()) return;
        const std::string_view form = data::form(data::one_of(_outer, 0), plural);
        const size_t           zero_at = form.find("{0}");
        if (zero_at == form.npos && !before) return;
        const Part kind = style == Style::Currency ? Part::Currency : style == Style::Percent ? Part::PercentSign : Part::Unit;
        std::string text(before ? form.substr(0, zero_at) : form.substr(zero_at + 3));
        if (style == Style::Currency) {
            if (const size_t at = text.find("{1}"); at != text.npos) text.replace(at, 3, data::form(or_code(_name_of), plural));
        } else if (_per.data()) {
            // The unit stands at {0} of the one that it is divided by
            const size_t zero = _per.find("{0}");
            std::string one(_per.substr(0, zero)), two(zero == _per.npos ? std::string_view() : _per.substr(zero + 3));
            if (const size_t at = two.find("{1}"); at != two.npos) {
                std::string_view name = _per_one;
                if (const size_t number = name.find("{0}"); number != name.npos) name = number ? name.substr(0, number) : name.substr(number + 3);
                while (!name.empty() && space_at(name)) name.remove_prefix(space_at(name));
                two.replace(at, 3, name);
            }
            text = zero_at == form.npos ? one + text + two : before ? one + text : text + two;
        }
        out.add(kind, text);
    }
    static size_t space_at(std::string_view text) { // the size of a space that it begins with
        const char* p = text.data();
        if (text.empty() || utf8::category(utf8::take(p, text.data() + text.size())) != utf8::Category::Zs) return 0;
        return static_cast<size_t>(p - text.data());
    }
};

} // namespace intl

#endif
