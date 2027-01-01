// Decimal numbers of any length, and their rounding (ECMA-402 16.5, FormatNumericToString)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_DECIMAL_H
#define LIB_INTL_DECIMAL_H

#include <algorithm>
#include <charconv>
#include <cmath>
#include <cstdint>
#include <string>
#include <string_view>
#include <tuple>

namespace intl {

enum class Rounding : uint8_t { Ceil, Floor, Expand, Trunc, HalfCeil, HalfFloor, HalfExpand, HalfTrunc, HalfEven };
inline constexpr const char* kRoundingNames[] = {"ceil", "floor", "expand", "trunc", "halfCeil", "halfFloor", "halfExpand", "halfTrunc", "halfEven"};

struct Decimal {
    enum class Kind : uint8_t { Finite, Infinite, Nan };
    std::string digits; // 0.DIGITS * 10^point, without 0 at either end; empty for 0
    int64_t     point = 0;
    bool        negative = false;
    Kind        kind = Kind::Finite;

    Decimal() = default;
    explicit Decimal(double v) : negative(std::signbit(v)) {
        if (!std::isfinite(v)) {
            kind = std::isnan(v) ? Kind::Nan : Kind::Infinite;
            negative = negative && !std::isnan(v);
            return;
        }
        if (v == 0.0) return;
        char buffer[32]; // the shortest form of a double has 17 digits at most
        const char* const end = std::to_chars(buffer, buffer + sizeof(buffer), std::fabs(v), std::chars_format::scientific).ptr;
        const char* const e = std::find(static_cast<const char*>(buffer), end, 'e');
        int exponent = 0;
        std::from_chars(e + (e[1] == '+' ? 2 : 1), end, exponent);
        digits.assign(buffer, 1);
        if (e > buffer + 2) digits.append(buffer + 2, static_cast<size_t>(e - buffer - 2));
        point = exponent + 1;
        trim();
    }
    // Digits with a point between them, if `text` is that; the exponent comes on top
    Decimal(std::string_view text, bool minus, int64_t exponent = 0) : negative(minus) {
        const size_t dot = std::min(text.find('.'), text.size());
        digits = text.substr(0, dot);
        if (dot < text.size()) digits += text.substr(dot + 1);
        point = static_cast<int64_t>(dot) + exponent;
        const size_t zeros = std::min(digits.find_first_not_of('0'), digits.size());
        digits.erase(0, zeros);
        point -= static_cast<int64_t>(zeros);
        trim();
    }

    bool    is_zero() const { return digits.empty(); }
    int64_t magnitude() const { return is_zero() ? 0 : point - 1; } // of the first digit

    // To a multiple of `increment` units of the digit that stands `places` behind the point
    void round(int64_t places, unsigned increment, Rounding mode) {
        const int64_t keep = point + places;
        const int64_t size = static_cast<int64_t>(digits.size());
        if (is_zero() || (keep >= size && increment == 1)) return;
        std::string kept = digits.substr(0, static_cast<size_t>(std::clamp<int64_t>(keep, 0, size)));
        if (keep > size) kept.append(static_cast<size_t>(keep - size), '0');
        unsigned rest = 0;
        for (const char c : kept) rest = (rest * 10 + static_cast<unsigned>(c - '0')) % increment;
        // What is cut off, against the half of a step
        const size_t cut = keep < 0 ? 0 : static_cast<size_t>(std::min(keep, size));
        const bool tail = cut < digits.size();
        if (!rest && !tail) return;
        int half = 0;
        if (increment == 1) half = keep < 0 || digits[cut] < '5' ? -1 : digits[cut] > '5' || cut + 1 < digits.size() ? 1 : 0;
        else half = 2 * rest < increment ? (increment % 2 && 2 * rest + 1 == increment ? half_of_tail(keep, cut) : -1) : 2 * rest > increment || tail ? 1 : 0;
        bool up = half > 0;
        switch (mode) {
        case Rounding::Ceil: up = !negative; break;
        case Rounding::Floor: up = negative; break;
        case Rounding::Expand: up = true; break;
        case Rounding::Trunc: up = false; break;
        case Rounding::HalfCeil: up |= half == 0 && !negative; break;
        case Rounding::HalfFloor: up |= half == 0 && negative; break;
        case Rounding::HalfExpand: up |= half == 0; break;
        case Rounding::HalfTrunc: break;
        case Rounding::HalfEven: up |= half == 0 && odd(kept, increment); break;
        }
        add(kept, up ? static_cast<int>(increment - rest) : -static_cast<int>(rest));
        digits = std::move(kept);
        point = static_cast<int64_t>(digits.size()) - places;
        const size_t zeros = std::min(digits.find_first_not_of('0'), digits.size());
        digits.erase(0, zeros);
        point -= static_cast<int64_t>(zeros);
        trim();
    }

    std::string integer() const {
        if (point <= 0) return "0";
        std::string out = digits.substr(0, static_cast<size_t>(point));
        out.resize(static_cast<size_t>(point), '0');
        return out;
    }
    std::string fraction(int64_t least) const {
        std::string out(static_cast<size_t>(is_zero() || point > 0 ? 0 : -point), '0');
        if (static_cast<int64_t>(digits.size()) > point) out += digits.substr(static_cast<size_t>(std::max<int64_t>(point, 0)));
        if (static_cast<int64_t>(out.size()) < least) out.resize(static_cast<size_t>(least), '0');
        return out;
    }

private:
    void trim() {
        digits.resize(digits.find_last_not_of('0') + 1);
        if (digits.empty()) point = 0;
    }
    int half_of_tail(int64_t keep, size_t cut) const { // the cut off digits against 0.5
        if (keep < 0 || cut >= digits.size() || digits[cut] < '5') return -1;
        return digits[cut] > '5' || cut + 1 < digits.size() ? 1 : 0;
    }
    static void add(std::string& number, int n) {
        for (size_t i = number.size(); i > 0 && n != 0; --i) {
            const int sum = number[i - 1] - '0' + n;
            const int digit = (sum % 10 + 10) % 10;
            number[i - 1] = static_cast<char>('0' + digit);
            n = (sum - digit) / 10;
        }
        if (n > 0) number.insert(0, std::to_string(n));
    }
    // Whether the number below in steps of `increment` is odd
    static bool odd(const std::string& number, unsigned increment) {
        unsigned rest = 0;
        for (const char c : number) rest = (rest * 10 + static_cast<unsigned>(c - '0')) % (2 * increment);
        return rest >= increment;
    }
};

// How many digits a number is written with
struct Digits {
    enum class Type : uint8_t { Fraction, Significant, More, Less }; // More and Less: of both the one with more or less precision
    int      min_integer = 1, min_fraction = 0, max_fraction = 3, min_significant = 1, max_significant = 21;
    unsigned increment = 1;
    Type     type = Type::Fraction;
    Rounding mode = Rounding::HalfExpand;
    bool     strip_zeros = false; // none behind an integer

    auto all() const {
        return std::tie(min_integer, min_fraction, max_fraction, min_significant, max_significant, increment, type, mode, strip_zeros);
    }
    friend bool operator==(const Digits& a, const Digits& b) { return a.all() == b.all(); }

    // Rounds the number and gives the least count of digits behind the point
    int64_t apply(Decimal& n) const {
        const auto significant = [&](Decimal& d) {
            d.round(max_significant - 1 - d.magnitude(), 1, mode);
            return min_significant - 1 - d.magnitude();
        };
        bool by_significant = type == Type::Significant;
        if (type == Type::More || type == Type::Less) {
            Decimal other = n;
            significant(other);
            const int64_t finest = other.magnitude() - max_significant + 1;
            by_significant = (finest <= -max_fraction) == (type == Type::More);
        }
        int64_t least = min_fraction;
        if (by_significant) least = significant(n);
        else n.round(max_fraction, increment, mode);
        return strip_zeros && n.point >= static_cast<int64_t>(n.digits.size()) ? 0 : least;
    }
};

} // namespace intl

#endif
