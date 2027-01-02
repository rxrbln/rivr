// Sorting of texts as Unicode's collation algorithm (UTS #10) and CLDR have it: the order of all languages and that of each one
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_COLLATION_H
#define LIB_INTL_COLLATION_H

#include "../unicode/normalize.h"
#include "../unicode/properties.h"
#include "locale.h"

// 0 leaves the orders of Chinese, Japanese and Korean for ideographs out; they are then in the order of Unicode
#ifndef LIB_INTL_IDEOGRAPHS
#define LIB_INTL_IDEOGRAPHS 1
#endif

#include "data/collations.h"
#if LIB_INTL_IDEOGRAPHS
#include "data/ideographs.h"
#endif

#include <algorithm>
#include <vector>

namespace intl {

// A weight has, from the top: 18 bits for the place among those of the root, 15 for what a locale has put behind it, 9 and 9 in the same
// way for the accents, 2 for the case, and 5 and 6 for the third level
using Weight = uint64_t;
inline constexpr unsigned kPrimary = 31, kPlace = kPrimary + 15, kSecondary = 13, kCase = 11;
constexpr uint64_t primary(Weight w) { return w >> kPrimary; }
constexpr uint32_t secondary(Weight w) { return static_cast<uint32_t>(w >> kSecondary) & 0x3ffffu; }
constexpr uint32_t tertiary(Weight w) { return static_cast<uint32_t>(w) & 0x1fffu; }

namespace data {

// How characters sort in one order. It is empty if its block is damaged
class Order {
public:
    // What a character has next to certain others: `before` and `after` are the numbers of those
    struct Context {
        uint32_t before, after, text, weights, count;
    };
    struct Entry {
        Weight         weight;
        const Context* contexts; // the longest ones first, the last one is without others; null if there is only the weight
        size_t         count;
    };

    Order() = default;
    Order(const uint64_t* words, const Block& block, size_t end) {
        std::unique_ptr<uint8_t[]> raw(new (std::nothrow) uint8_t[block.size]);
        if (!raw) return;
        flate::BitReader<Bytes> bits{{words}, end, block.at, 0u, 0u};
        flate::Buffer out{raw.get(), block.size};
        if (flate::inflate(bits, out) && out.size == block.size && read(raw.get(), block.size)) return;
        _runs.reset();
        _moves.reset();
        _run_count = _move_count = _page_count = 0;
    }

    bool find(uint32_t c, Entry& to) const {
        const size_t page = c >> 8;
        if (page + 1 >= _page_count) return false;
        size_t lo = _pages[page], hi = std::min<size_t>(_pages[page + 1] + 1u, _run_count);
        while (lo < hi) { // the first run that ends behind c
            const size_t mid = (lo + hi) / 2;
            if (_runs[mid].first + (_runs[mid].size >> 2) <= c) lo = mid + 1;
            else hi = mid;
        }
        if (lo == _run_count || c < _runs[lo].first) return false;
        const Run& run = _runs[lo];
        const uint32_t step = run.size & 3u, n = c - run.first;
        if (step == 3) to = {0, &_contexts[run.weight >> 32], static_cast<uint32_t>(run.weight)};
        else to = {run.weight + (step == 1 ? uint64_t{n} << kPlace : step == 2 ? uint64_t{n} << kPrimary : 0), nullptr, 0};
        return true;
    }
    const uint32_t* text(const Context& c) const { return &_text[c.text]; }
    const Weight*   weights(const Context& c) const { return &_weights[c.weights]; }
    bool            empty() const { return _run_count == 0 && _move_count == 0; }

    // A weight of the root, in the order that the scripts have here
    Weight moved(Weight w) const {
        const uint32_t place = static_cast<uint32_t>(w >> kPlace);
        for (size_t i = 0; i < _move_count; ++i)
            if (place < _moves[i].end) return w + (static_cast<uint64_t>(_moves[i].by) << kPlace);
        return w;
    }

private:
    struct Run {
        uint32_t first, size; // the lowest two bits say what the next character has: 0 the same, 1 the next place, 2 the next behind it, 3 see contexts
        Weight   weight;
    };
    struct Move {
        uint32_t end, by;
    };
    std::unique_ptr<Run[]>      _runs;
    std::unique_ptr<uint32_t[]> _pages; // for each 256 characters the first run that ends behind their start
    std::unique_ptr<Context[]>  _contexts;
    std::unique_ptr<uint32_t[]> _text;
    std::unique_ptr<Weight[]>   _weights;
    std::unique_ptr<Move[]>     _moves;
    size_t                      _run_count = 0, _page_count = 0, _move_count = 0;

    struct Column {
        const uint8_t *at = nullptr, *end = nullptr;
        size_t         left = 0;
        bool           bad = false;

        uint32_t next() {
            uint32_t out = 0;
            for (unsigned shift = 0; at < end && shift < 28; shift += 7) {
                const uint8_t byte = *at++;
                out |= static_cast<uint32_t>(byte & 0x7fu) << shift;
                if (byte < 0x80u) return out;
            }
            bad = true;
            return 0;
        }
        uint32_t step() { // with a sign, to be added
            const uint32_t n = next();
            return n & 1u ? ~(n >> 1) : n >> 1;
        }
    };
    template <class T> static bool make(std::unique_ptr<T[]>& to, size_t n) {
        to.reset(new (std::nothrow) T[n + 1]);
        return to != nullptr;
    }

    bool read(const uint8_t* raw, size_t size) {
        Column head{raw, raw + size}, c[7]; // moves; characters; numbers of them; places; those behind them; second and third weights
        const uint32_t moves = head.next(), runs = head.next(), contexts = head.next(), weights = head.next(), chars = head.next();
        size_t left = 0;
        for (Column& column : c) left += column.left = head.next();
        if (head.bad || left != static_cast<size_t>(head.end - head.at)) return false;
        for (Column& column : c) column.at = head.at, column.end = head.at += column.left;
        if (std::max({moves, runs, contexts, weights, chars}) > size) return false; // each has a byte of its own, or more
        if (!make(_moves, moves) || !make(_runs, runs) || !make(_contexts, contexts) || !make(_weights, weights) || !make(_text, chars)) return false;

        for (uint32_t i = 0, place = 0; i < moves; ++i) {
            const uint32_t n = c[0].next(), to = c[0].next();
            _moves[i] = {place + n, to - place};
            place += n;
        }
        uint32_t place = 0, behind = 0;
        const auto weight = [&] {
            place += c[3].step();
            behind += c[4].step();
            const Weight w = static_cast<uint64_t>(place & 0x3ffffu) << kPlace | static_cast<uint64_t>(behind & 0x7fffu) << kPrimary;
            const uint64_t accent = c[5].next() & 0x3ffffu;
            return w | accent << kSecondary | (c[6].next() & 0x1fffu);
        };
        uint32_t next = 0, context = 0;
        for (uint32_t i = 0; i < runs; ++i) {
            const uint32_t first = next + c[1].next(), count = c[2].next(), step = count & 3u, n = count >> 2;
            if (first < next || first > 0x10ffffu || n == 0 || n > 0x110000u - first) return false;
            _runs[i] = {first, count, 0};
            next = first + n;
            if (step == 3) {
                const uint32_t own = c[3].next();
                if (own == 0 || own > contexts - context) return false;
                _runs[i].weight = static_cast<uint64_t>(context) << 32 | own;
                context += own;
                continue;
            }
            _runs[i].weight = weight();
            place += step == 1 ? n - 1 : 0;
            behind += step == 2 ? n - 1 : 0;
        }
        if (context != contexts) return false;
        uint32_t texts = 0, used = 0;
        for (uint32_t i = 0; i < contexts; ++i) {
            const uint32_t before = c[1].next(), after = c[1].next(), count = c[1].next();
            if (before > chars - texts || after > chars - texts - before || count > weights - used) return false;
            _contexts[i] = {before, after, texts, used, count};
            for (uint32_t k = 0; k < before + after; ++k) _text[texts++] = c[1].next();
            for (uint32_t k = 0; k < count; ++k) _weights[used++] = weight();
        }
        for (uint32_t i = 0; i < runs; ++i) { // the last one of each has to fit always
            if ((_runs[i].size & 3u) != 3) continue;
            const Context& last = _contexts[(_runs[i].weight >> 32) + static_cast<uint32_t>(_runs[i].weight) - 1];
            if (last.before || last.after) return false;
        }
        for (const Column& column : c)
            if (column.bad || column.at != column.end) return false;
        _page_count = runs ? (next - 1) / 256u + 2u : 0;
        if (!make(_pages, _page_count)) return false;
        for (size_t page = 0, run = 0; page < _page_count; ++page) {
            while (run < runs && _runs[run].first + (_runs[run].size >> 2) <= page * 256u) ++run;
            _pages[page] = static_cast<uint32_t>(run);
        }
        _run_count = runs;
        _move_count = moves;
        return true;
    }
};

} // namespace data

inline data::Area<std::size(data::kCollationsBlocks) - 1, data::Order> collations(data::kCollationsPacked, data::kCollationsBlocks);
#if LIB_INTL_IDEOGRAPHS
inline data::Area<std::size(data::kIdeographsBlocks) - 1, data::Order> ideographs(data::kIdeographsPacked, data::kIdeographsBlocks);
#endif

enum class Sensitivity : uint8_t { Base, Accent, Case, Variant };
enum class CaseFirst : uint8_t { Off, Lower, Upper };

struct CollationOptions {
    Sensitivity sensitivity = Sensitivity::Variant;
    CaseFirst   case_first = CaseFirst::Off;
    bool        numeric = false;
    bool        ignore_punctuation = false;
};

// Where the orders begin that are not before those of a locale and a type: they are sorted by both
constexpr size_t collation_of(Locale locale, uint8_t type) {
    size_t from = 0, to = std::size(data::kCollations);
    while (from < to) {
        const size_t at = (from + to) / 2;
        const data::Collation& c = data::kCollations[at];
        if (c.locale < locale || (c.locale == locale && c.type < type)) from = at + 1;
        else to = at;
    }
    return from;
}

// The number of the order that a locale has for a type as in -u-co-, "" for its usual one; kNoOrder if it has no such type
inline constexpr uint8_t kNoOrder = 0xff;
inline uint8_t find_order(Locale locale, std::string_view type) {
    uint8_t wanted = data::kStandardType;
    if (type.empty()) {
        for (Locale l = locale;; l = data::kLocales[l].parent) {
            const auto* own = std::find_if(std::begin(data::kDefaultCollations), std::end(data::kDefaultCollations), [&](const auto& d) { return d.locale == l; });
            if (own != std::end(data::kDefaultCollations)) wanted = own->type;
            if (own != std::end(data::kDefaultCollations) || l == kRoot) break;
        }
    } else if (!each_text(data::kCollationTypes, [&](size_t i, std::string_view name) { return name == type && (wanted = static_cast<uint8_t>(i), true); })) {
        return kNoOrder;
    }
    for (Locale l = locale;; l = data::kLocales[l].parent) {
        const size_t at = collation_of(l, wanted);
        if (at < std::size(data::kCollations) && data::kCollations[at].locale == l && data::kCollations[at].type == wanted) return data::kCollations[at].order;
        if (l == kRoot) return kNoOrder;
    }
}

// Calls put(type) for the types that a locale has besides the usual one and the one for searches
template <class Put> void each_collation(Locale locale, Put&& put) {
    each_text(data::kCollationTypes, [&](size_t i, std::string_view name) {
        if (i == data::kStandardType || i == data::kSearchType) return false;
        for (Locale l = locale;; l = data::kLocales[l].parent) {
            for (const data::Collation& c : data::kCollations)
                if (c.locale == l && c.type == i) return put(name), false;
            if (l == kRoot) return false;
        }
    });
}

namespace sorting {

inline constexpr uint32_t kFewLatin = 0x180; // what the fast way can have: up to here UTF-8 has one byte, or two that begin with C2 to C5
inline constexpr uint16_t kSlow = 7;

constexpr size_t latin_place(uint32_t c) { return c < kFewLatin ? c : c >= 0x300 && c < 0x370 ? c - 0x300 + kFewLatin : ~size_t{0}; }

inline int digit(uint32_t c) {
    if (c < 0x80) return c >= '0' && c <= '9' ? static_cast<int>(c - '0') : -1;
    const uint32_t zero = *(std::upper_bound(std::begin(data::kZeros), std::end(data::kZeros), c) - 1);
    return c - zero < 10 ? static_cast<int>(c - zero) : -1;
}

// The weights of a character next to others
struct Found {
    Weight                        first = 0;
    const Weight*                 rest = nullptr;
    size_t                        count = 1;
    const data::Order*            order = nullptr; // whose contexts these are
    const data::Order::Context*   contexts = nullptr;
    size_t                        contexts_count = 0;
    bool                          root = false; // the weights are those of the root
};

// An order with what it has from others, and a table for the fast way
class Tailored {
public:
    Tailored(const data::Order* own, const data::Order* above) : _own(own), _above(above) {
        if (_own && _own->empty()) _own = nullptr;
        if (_own || _above) fill();
    }

    Found find(uint32_t c) const {
        data::Order::Entry e;
        if (const data::Order* order = owner(c, e)) return {e.weight, nullptr, 1, order, e.contexts, e.count, false};
        const size_t place = latin_place(c);
        if (place < std::size(data::kLatin) && (data::kLatinRest[place] & 7u) != kSlow)
            return {data::kLatin[place], &data::kLatinMore[data::kLatinRest[place] >> 3], 1u + (data::kLatinRest[place] & 7u), nullptr, nullptr, 0, true};
        const data::Order& root = collations.sheet(0);
        if (root.find(c, e)) return {e.weight, nullptr, 1, &root, e.contexts, e.count, true};
        // Not assigned, or an ideograph of no order: behind all others, as Unicode has them
        return {static_cast<uint64_t>(data::kPlaces + (c >> 15)) << kPlace | static_cast<uint64_t>(c & 0x7fffu) << kPrimary | data::kCommon, nullptr, 1,
                nullptr, nullptr, 0, false};
    }
    Weight moved(Weight w) const { return _own ? _own->moved(w) : w; }
    // No letters of the fast way join others, so that the part that two texts have in common can be left out
    bool lone() const { return _lone; }

    const uint64_t* latin() const { return _first.empty() ? data::kLatin : _first.data(); }
    const uint16_t* latin_rest() const { return _rest.empty() ? data::kLatinRest : _rest.data(); }
    const uint64_t* latin_more() const { return _rest.empty() ? data::kLatinMore : _more.data(); }

private:
    const data::Order *   _own, *_above;
    std::vector<uint64_t> _first, _more;
    std::vector<uint16_t> _rest;
    bool                  _lone = true;

    const data::Order* owner(uint32_t c, data::Order::Entry& e) const {
        return _own && _own->find(c, e) ? _own : _above && _above->find(c, e) ? _above : nullptr;
    }
    inline void fill();
};

// Passes the weights of a text on, for characters of Latin languages only: at others it ends and is `bad`
class Fast {
public:
    Fast(const Tailored& order, std::string_view text, bool numeric)
        : _first(order.latin()), _more(order.latin_more()), _rest(order.latin_rest()), _text(text), _numeric(numeric) {}

    void restart() { _at = 0, _left = nullptr, _left_end = nullptr, _digits = 0; }
    bool bad() const { return _bad; }
    bool next(Weight& to) {
        if (_left != _left_end) return to = *_left++, true;
        if (_digits) return group(to);
        if (_at == _text.size()) return false;
        uint32_t c = static_cast<uint8_t>(_text[_at++]);
        if (c >= 0x80) {
            if (c < 0xC2 || c > 0xC5 || _at == _text.size()) return _bad = true, false;
            c = (c & 0x1fu) << 6 | (static_cast<uint8_t>(_text[_at++]) & 0x3fu);
        } else if (_numeric && c >= '0' && c <= '9') {
            --_at;
            while (_at + 1 < _text.size() && _text[_at] == '0' && is_digit(_at + 1)) ++_at;
            size_t end = _at;
            while (is_digit(end)) ++end;
            if (end < _text.size() && static_cast<uint8_t>(_text[end]) > 0xC5) return _bad = true, false; // these can be digits, too
            _digits = std::min(end - _at, kMostDigits);
            to = number(_digits);
            return true;
        }
        const uint16_t rest = _rest[c];
        if ((rest & 7u) == kSlow || (_at < _text.size() && static_cast<uint8_t>(_text[_at]) > 0xC5)) return _bad = true, false;
        if (rest & 7u) _left = &_more[rest >> 3], _left_end = _left + (rest & 7u);
        to = _first[c];
        return true;
    }

    // The first weight of a character of ASCII with nothing behind it that could join, else 0
    static Weight ascii(const Tailored& order, std::string_view text, size_t at) {
        const uint8_t c = at < text.size() ? static_cast<uint8_t>(text[at]) : uint8_t{0x80};
        if (c >= 0x80 || (order.latin_rest()[c] & 7u) == kSlow || (at + 1 < text.size() && static_cast<uint8_t>(text[at + 1]) > 0xC5)) return 0;
        return order.latin()[c];
    }

    // A number is a weight by the count of its digits, and one for each four of them; more digits begin another one
    static constexpr size_t kMostDigits = 32000;
    static constexpr Weight number(size_t n) { return static_cast<uint64_t>(data::kPlaceOfNumbers) << kPlace | uint64_t{n} << kPrimary | data::kCommon; }

private:
    const uint64_t * _first, *_more;
    const uint16_t*  _rest;
    std::string_view _text;
    size_t           _at = 0, _digits = 0;
    const uint64_t * _left = nullptr, *_left_end = nullptr;
    bool             _numeric, _bad = false;

    bool is_digit(size_t i) const { return i < _text.size() && _text[i] >= '0' && _text[i] <= '9'; }
    bool group(Weight& to) {
        size_t value = 0;
        for (int i = 0; i < 4 && _digits; ++i, --_digits) value = value * 10 + static_cast<size_t>(_text[_at++] - '0');
        to = number(value + 1);
        return true;
    }
};

// The same for all texts
class Full {
public:
    Full(const Tailored& order, std::string_view text, bool numeric) : _order(&order), _text(text), _from(text.data()), _numeric(numeric) { _chars.reserve(std::min<size_t>(text.size() + 1, 64)); }

    void restart() {
        _chars.clear();
        _from = _text.data();
        _at = _ready = _digits = _given = _found.count = 0;
        _marks = false;
    }
    bool bad() const { return false; }
    bool next(Weight& to) {
        while (_given == _found.count) {
            if (_digits) return group(to);
            const uint32_t c = ahead(0);
            if (c == kNone) return false;
            if (_numeric && digit(c) >= 0) return digits(to);
            _found = _order->find(c);
            _given = 0;
            ++_at;
            if (_found.contexts) choose();
        }
        to = _found.rest && _given ? _found.rest[_given - 1] : _found.first;
        if (_found.root) to = _order->moved(to);
        ++_given;
        return true;
    }

private:
    static constexpr uint32_t kNone = ~0u;
    const Tailored*           _order;
    std::string_view          _text;
    const char*               _from;  // what is not read yet
    std::vector<uint32_t>     _chars; // decomposed
    size_t                    _at = 0, _ready = 0; // the marks behind _ready can change their order
    size_t                    _digits = 0, _given = 0;
    Found                     _found = {0, nullptr, 0, nullptr, nullptr, 0, false};
    bool                      _numeric, _marks = false; // behind _ready


    uint32_t ahead(size_t n) {
        while (_at + n >= _ready)
            if (!read()) return kNone;
        return _chars[_at + n];
    }
    static uint8_t mark(uint32_t c) { return utf8::combining_class(c); }
    bool read() { // up to the next character that is no mark
        const char* const end = _text.data() + _text.size();
        if (_from == end) {
            if (_ready == _chars.size()) return false;
            arrange(_chars.size());
            return true;
        }
        constexpr size_t kKept = 64;
        if (_at > 4 * kKept) { // contexts look back a few characters
            _chars.erase(_chars.begin(), _chars.begin() + static_cast<std::ptrdiff_t>(_at - kKept));
            _ready -= _at - kKept;
            _at = kKept;
        }
        uint32_t c = utf8::take_wtf(_from, end);
        if (c == utf8::kInvalid) c = 0xFFFD;
        const auto add = [&](uint32_t part) {
            if (mark(part)) _marks = true;
            else arrange(_chars.size());
            _chars.push_back(part);
        };
        static constexpr uint8_t kTaken = utf8::data::not_yes(utf8::Form::D);
        if (c >= 0xC0 && (c < 0xD800 || c >= 0xE000) && utf8::data::mark(c).checks & kTaken) utf8::decompose(c, false, add);
        else add(c);
        return true;
    }
    void arrange(size_t end) { // all before `end` is complete
        if (_marks) {
            for (size_t i = _ready; i < end;) {
                size_t k = i;
                while (k < end && mark(_chars[k])) ++k;
                if (k - i > 1)
                    std::stable_sort(_chars.begin() + static_cast<std::ptrdiff_t>(i), _chars.begin() + static_cast<std::ptrdiff_t>(k),
                                     [](uint32_t x, uint32_t y) { return mark(x) < mark(y); });
                i = k + 1;
            }
            _marks = false;
        }
        _ready = end;
    }

    // UTS #10, S2.1: the longest context, then the marks behind it that join it over others
    void choose() {
        const data::Order::Context *all = _found.contexts, *of = nullptr;
        for (size_t i = 0; !of; ++i) { // the last one fits always
            const uint32_t* text = _found.order->text(all[i]);
            bool fits = all[i].before < _at; // _at is behind the character
            for (size_t k = 0; fits && k < all[i].before; ++k) fits = _chars[_at - 1 - all[i].before + k] == text[k];
            for (size_t k = 0; fits && k < all[i].after; ++k) fits = ahead(k) == text[all[i].before + k];
            if (fits) of = &all[i];
        }
        _at += of->after;
        uint8_t last = 0;
        for (size_t k = 0;;) {
            const uint32_t c = ahead(k);
            const uint8_t type = c == kNone ? uint8_t{0} : mark(c);
            if (type == 0) break;
            const data::Order::Context* longer = type == last ? nullptr : with(of, c);
            if (longer) {
                of = longer;
                _chars.erase(_chars.begin() + static_cast<std::ptrdiff_t>(_at + k));
                --_ready;
            } else {
                last = type;
                ++k;
            }
        }
        _found.count = of->count;
        _found.rest = _found.order->weights(*of);
        if (of->count) _found.first = *_found.rest++;
    }
    const data::Order::Context* with(const data::Order::Context* of, uint32_t c) const {
        const uint32_t* text = _found.order->text(*of);
        for (size_t i = 0; i < _found.contexts_count; ++i) {
            const data::Order::Context& other = _found.contexts[i];
            const uint32_t* its = _found.order->text(other);
            if (other.before == of->before && other.after == of->after + 1 && std::equal(text, text + of->before + of->after, its) &&
                its[of->before + of->after] == c)
                return &other;
        }
        return nullptr;
    }

    bool digits(Weight& to) {
        const auto value = [&](size_t i) {
            const uint32_t c = ahead(i);
            return c == kNone ? -1 : digit(c);
        };
        while (value(0) == 0 && value(1) >= 0) ++_at;
        while (_digits < Fast::kMostDigits && value(_digits) >= 0) ++_digits;
        to = Fast::number(_digits);
        return true;
    }
    bool group(Weight& to) {
        size_t value = 0;
        for (int i = 0; i < 4 && _digits; ++i, --_digits) value = value * 10 + static_cast<size_t>(digit(_chars[_at++]));
        to = Fast::number(value + 1);
        return true;
    }
};

inline void Tailored::fill() {
    std::vector<uint64_t> first(std::size(data::kLatin)), more;
    std::vector<uint16_t> rest(std::size(data::kLatin));
    for (uint32_t c = 0; c < kFewLatin; ++c) {
        bool slow = false;
        utf8::decompose(c, false, [&](uint32_t part) {
            data::Order::Entry e;
            const data::Order* order = owner(part, e);
            if (!order) slow |= latin_place(part) >= std::size(data::kLatin) || (data::kLatinRest[latin_place(part)] & 7u) == kSlow;
            for (size_t i = 0; order && e.contexts && i < e.count; ++i)
                slow |= e.contexts[i].before || (e.contexts[i].after && utf8::combining_class(order->text(e.contexts[i])[0]) == 0);
        });
        char text[utf8::kMostBytes];
        Full weights(*this, {text, slow ? size_t{0} : utf8::encode(c, text)}, false);
        const size_t at = more.size();
        size_t n = 0;
        for (Weight w; weights.next(w); ++n) {
            if (n == 0) first[c] = w;
            else more.push_back(w);
        }
        _lone &= !slow || c == 0xB7; // this one looks at the letter before it
        rest[c] = static_cast<uint16_t>(slow || n > kSlow || at >= 0x2000 ? kSlow : at << 3 | (n ? n - 1 : 0));
    }
    _first = std::move(first);
    _rest = std::move(rest);
    _more = std::move(more);
}

inline const Tailored& tailored(uint8_t number) {
    static std::atomic<const Tailored*> made[std::size(data::kOrders)];
    const Tailored* known = made[number].load(std::memory_order_acquire);
    if (known) return *known;
    const data::OrderOfTexts& order = data::kOrders[number];
    const data::Order* own = nullptr;
    if (number != 0) {
#if LIB_INTL_IDEOGRAPHS
        own = order.flags & data::kIdeographs ? &ideographs.sheet(order.block) : &collations.sheet(order.block);
#else
        if (!(order.flags & data::kIdeographs)) own = &collations.sheet(order.block);
#endif
    }
    const Tailored* now = new Tailored(own, order.flags & data::kSearch ? &collations.sheet(data::kOrders[data::kOrderOfSearch].block) : nullptr);
    const Tailored* first = nullptr; // another thread can have been faster
    if (made[number].compare_exchange_strong(first, now, std::memory_order_acq_rel)) return *now;
    delete now;
    return *first;
}

} // namespace sorting

class Collator {
public:
    Collator() : Collator(0, {}) {}
    Collator(uint8_t order, const CollationOptions& options)
        : _order(&sorting::tailored(order)), _options(options), _backward((data::kOrders[order].flags & data::kAccentsBackward) != 0) {}

    // What an order has if the options do not say it
    static bool ignores_punctuation(uint8_t order) { return (data::kOrders[order].flags & data::kIgnoresPunctuation) != 0; }
    static CaseFirst case_first(uint8_t order) { return data::kOrders[order].flags & data::kUpperFirst ? CaseFirst::Upper : CaseFirst::Off; }

    const CollationOptions& options() const { return _options; }

    // Less than 0 if a is before b, 0 if they are the same for these options. The texts are UTF-8, also with halves of pairs
    int compare(std::string_view a, std::string_view b) const {
        if (a == b) return 0;
        int out = 0;
        const size_t same = _order->lone() ? common(a, b) : 0;
        if (_order->lone() && !_options.numeric && !_options.ignore_punctuation) { // mostly the first letters that differ decide
            size_t at = same;
            while (at < a.size() && at < b.size() && a[at] == b[at]) ++at;
            const Weight x = primary(sorting::Fast::ascii(*_order, a, at)), y = primary(sorting::Fast::ascii(*_order, b, at));
            if (x && y && x != y) return x < y ? -1 : 1;
        }
        if (!by_levels<sorting::Fast>(a.substr(same), b.substr(same), out)) by_levels<sorting::Full>(a, b, out);
        return out;
    }

private:
    const sorting::Tailored* _order;
    CollationOptions         _options;
    bool                     _backward;

    // Where the last character begins that both texts have at the start, with all digits before it
    size_t common(std::string_view a, std::string_view b) const {
        const size_t most = std::min(a.size(), b.size());
        size_t n = 0;
        for (uint64_t x, y; n + 8 <= most; n += 8) {
            std::memcpy(&x, a.data() + n, 8);
            std::memcpy(&y, b.data() + n, 8);
            if (x != y) break;
        }
        while (n < most && a[n] == b[n]) ++n;
        const auto back = [&] {
            while (n > 0 && (static_cast<uint8_t>(a[--n]) & 0xC0u) == 0x80) {}
        };
        if (n < most ? (a[n] & 0xC0) == 0x80 || (b[n] & 0xC0) == 0x80 : false) back();
        back();
        while (_options.numeric && n > 0 && a[n] >= '0' && a[n] <= '9') --n;
        return n;
    }

    // The weights of a text that are not all ignored
    template <class Text> struct Weights {
        Text text;
        bool skips, skipping = false;

        Weight next() { // 0 at the end
            for (Weight w; text.next(w);) {
                if (w == 0) continue;
                if (skips) { // UTS #10, 4.1: punctuation, and marks behind it. Place 1 is that of U+FFFE, which separates fields
                    if (skipping && primary(w) == 0) continue;
                    const uint64_t place = w >> kPlace;
                    skipping = place > 1 && place <= data::kLastPunctuation;
                    if (skipping) continue;
                }
                return w;
            }
            return 0;
        }
        void restart() { text.restart(), skipping = false; }
    };

    template <class Text, class Level> static int level(Weights<Text>& a, Weights<Text>& b, Level&& of) {
        const auto next = [&](Weights<Text>& from) {
            uint64_t out = 0;
            for (Weight w; out == 0 && (w = from.next()) != 0;) out = of(w);
            return out;
        };
        for (;;) {
            const uint64_t x = next(a), y = next(b);
            if (x != y) return x < y ? -1 : 1;
            if (x == 0) return 0;
        }
    }

    template <class Text> bool by_levels(std::string_view one, std::string_view other, int& out) const { // false: the texts need the other way
        Weights<Text> a{Text(*_order, one, _options.numeric), _options.ignore_punctuation}, b{Text(*_order, other, _options.numeric), _options.ignore_punctuation};
        const auto restart = [&] { a.restart(), b.restart(); };
        out = level(a, b, [](Weight w) { return primary(w); });
        if (a.text.bad() || b.text.bad()) return false;
        if (out) return true;
        const Sensitivity sensitivity = _options.sensitivity;
        const CaseFirst by_case = _options.case_first;
        if (sensitivity == Sensitivity::Accent || sensitivity == Sensitivity::Variant) {
            restart();
            out = _backward ? backward(a, b) : level(a, b, [](Weight w) { return uint64_t{secondary(w)}; });
            if (out || sensitivity == Sensitivity::Accent) return true;
        }
        if (sensitivity == Sensitivity::Case) {
            restart();
            out = level(a, b, [](Weight w) { return primary(w) ? 1u + (tertiary(w) >> kCase) : uint64_t{0}; });
            if (by_case == CaseFirst::Upper) out = -out;
        }
        if (sensitivity != Sensitivity::Variant) return true;
        restart();
        out = level(a, b, [&](Weight w) -> uint64_t {
            const uint32_t t = tertiary(w);
            if (by_case == CaseFirst::Off) return t & ((1u << kCase) - 1u);
            if (by_case == CaseFirst::Lower || t == 0) return t;
            return w >> kSecondary ? t ^ 3u << kCase : t + (1u << kCase); // what has no base stays behind the others
        });
        return true;
    }

    // French in Canada: the last accent decides first
    template <class Text> static int backward(Weights<Text>& a, Weights<Text>& b) {
        std::vector<uint32_t> of[2];
        int i = 0;
        for (Weights<Text>* text : {&a, &b}) {
            for (Weight w; (w = text->next()) != 0;)
                if (secondary(w)) of[i].push_back(secondary(w));
            std::reverse(of[i].begin(), of[i].end());
            ++i;
        }
        return of[0] == of[1] ? 0 : of[0] < of[1] ? -1 : 1;
    }
};

} // namespace intl

#endif
