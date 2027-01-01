// Tests of lib/intl: its data, and numbers and plural forms as CLDR wants them
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#include "intl/number.h"
#include "intl/subtags.h"

#include <cstdio>
#include <cstring>
#include <new>
#include <string>
#include <utility>
#include <vector>

using namespace intl;

static int failed = 0, checked = 0;
static void same(const char* what, std::string_view is, std::string_view wanted) {
    checked++;
    if (is == wanted) return;
    failed++;
    std::printf("%s: \"%.*s\", not \"%.*s\"\n", what, (int)is.size(), is.data(), (int)wanted.size(), wanted.data());
}
#define CHECK(x) same(#x, (x) ? "true" : "false", "true")

// Out of a place whose memory is used again: a format must not keep views of itself
static NumberFormat made(std::string_view name, NumberOptions o) {
    const Locale locale = best_available(name);
    o.system = default_system(locale);
    alignas(NumberFormat) unsigned char memory[sizeof(NumberFormat)];
    NumberFormat* first = new (memory) NumberFormat(name, locale, o);
    NumberFormat moved(std::move(*first));
    first->~NumberFormat();
    std::memset(memory, '#', sizeof memory);
    return moved;
}
static std::string number(std::string_view name, const NumberOptions& o, double v) {
    Parts out(false);
    made(name, o).format(Decimal(v), out);
    return out.text;
}
static std::string range(std::string_view name, const NumberOptions& o, double from, double to) {
    Parts out(true);
    made(name, o).format_range(Decimal(from), Decimal(to), out);
    CHECK(out.list.empty() || out.list.back().end == out.text.size());
    return out.text;
}

// All blocks are whole, and what the data does not have it has from its parents
template <class A, size_t N> static void area(A& texts, const data::Block (&blocks)[N]) {
    for (size_t i = 0; i + 1 < N; i++) CHECK(texts.sheet(i).count() == blocks[i].count);
}

static void damaged() {
    // Each of the blocks of German with one bit changed, and cut: empty, or whole by chance, but nothing behind its end
    Locale german = kRoot;
    CHECK(find_locale("de", german));
    const size_t language = data::kLocales[german].block;
    const data::Block& block = data::kNumbersBlocks[language];
    const size_t end = data::kNumbersBlocks[language + 1].at;
    std::vector<uint64_t> words(std::begin(data::kNumbersPacked), std::begin(data::kNumbersPacked) + end / 8 + 1);
    CHECK(data::Sheet(words.data(), block, end).count() == block.count);
    size_t refused = 0;
    for (size_t at = block.at; at < end; at++) {
        words[at / 8] ^= uint64_t{1} << (at % 8 * 8 + at % 7);
        const data::Sheet changed(words.data(), block, end);
        refused += changed.count() == 0;
        for (uint16_t key = 0; key < 64; key++) (void)std::string(changed.find(german, key));
        words[at / 8] ^= uint64_t{1} << (at % 8 * 8 + at % 7);
        CHECK(data::Sheet(words.data(), block, at).count() == 0);
    }
    CHECK(refused > (end - block.at) / 2);
    const data::Block wrong[] = {{block.at, block.size - 1, block.count}, {block.at, block.size + 1, block.count}, {block.at, block.size, block.count + 1}, {block.at, block.size, block.count - 1}, {block.at + 1, block.size, block.count}};
    for (const data::Block& b : wrong) CHECK(data::Sheet(words.data(), b, end).count() == 0);

    // An area with damaged blocks for all but the root locale gives its texts
    static data::Block blocks[std::size(data::kNumbersBlocks)];
    for (size_t i = 0; i < std::size(blocks); i++) {
        blocks[i] = data::kNumbersBlocks[i];
        if (i > 0) blocks[i].size++;
    }
    static Area broken(data::kNumbersPacked, blocks);
    const size_t group = data::kNumberOfSystem + static_cast<size_t>(data::NumberItem::Group);
    same("damaged", find(broken, german, group), ",");
    same("whole", find(numbers, german, group), ".");
}

static std::string joined(const Subtags& tag) {
    std::string out = tag.language;
    for (const std::string& part : {tag.script, tag.region})
        if (!part.empty()) out += "-" + part;
    for (const std::string& part : tag.variants) out += "-" + part;
    return out;
}

static void tags() {
    const struct {
        Subtags     tag;
        const char *canonical, *most, *least;
    } kTags[] = {{{"zh", "", "TW", {}}, "zh-TW", "zh-Hant-TW", "zh-TW"},
                 {{"zh", "Hans", "HK", {}}, "zh-Hans-HK", "zh-Hans-HK", "zh-Hans-HK"},
                 {{"zh", "Hans", "CN", {}}, "zh-Hans-CN", "zh-Hans-CN", "zh"},
                 {{"sr", "", "ME", {}}, "sr-ME", "sr-Latn-ME", "sr-ME"},
                 {{"sh", "", "", {}}, "sr-Latn", "sr-Latn-RS", "sr-Latn"},
                 {{"iw", "", "", {}}, "he", "he-Hebr-IL", "he"},
                 {{"und", "Arab", "PK", {}}, "und-Arab-PK", "ur-Arab-PK", "ur"},
                 {{"und", "Latn", "", {}}, "und-Latn", "en-Latn-US", "en"},
                 {{"hy", "", "SU", {}}, "hy-AM", "hy-Armn-AM", "hy"},
                 {{"ru", "", "SU", {}}, "ru-RU", "ru-Cyrl-RU", "ru"},
                 {{"sgn", "", "DE", {}}, "gsg", "gsg", "gsg"},
                 {{"hy", "", "", {"arevmda"}}, "hyw", "hyw-Armn-AM", "hyw"},
                 {{"zh", "", "", {"hakka"}}, "hak", "hak-Hans-CN", "hak"},
                 {{"ja", "Latn", "", {"hepburn", "heploc"}}, "ja-Latn-alalc97", "ja-Latn-JP-alalc97", "ja-Latn-alalc97"},
                 {{"xx", "", "US", {}}, "xx-US", "xx-US", "xx-US"}};
    for (const auto& t : kTags) {
        Subtags tag = t.tag;
        canonicalize(tag);
        same("canonical", joined(tag), t.canonical);
        Subtags most = tag;
        maximize(most);
        same("most likely", joined(most), t.most);
        minimize(tag);
        same("least", joined(tag), t.least);
    }
    same("value", canonical_value("ca", "islamicc"), "islamic-civil");
    same("value, as it is", canonical_value("nu", "latn"), "latn");
}

int main() {
    CHECK(data::subtags.sheet(0).count() == data::kSubtagsBlocks[0].count);
    tags();
    area(numbers, data::kNumbersBlocks);
#if LIB_INTL_CURRENCIES
    area(currencies, data::kCurrenciesBlocks);
#endif
#if LIB_INTL_UNITS
    area(units, data::kUnitsBlocks);
#endif
    damaged();

    // Names of locales
    const struct {
        const char *name, *found;
    } kNames[] = {{"de", "de"}, {"de-XX", "de"}, {"zh-TW", "zh-TW"}, {"zh-Hant-XX", "zh-Hant"}, {"sr-RS", "sr-RS"}, {"xx", ""}, {"de-u-co-phonebk", "de"}, {"", ""}};
    for (const auto& n : kNames) {
        std::string_view name = n.name;
        best_available(name);
        same(n.name, name, n.found);
    }

    NumberOptions o;
    same("en", number("en", o, 1234567.891), "1,234,567.891");
    same("de", number("de", o, -1234567.891), "-1.234.567,891");
    same("hi", number("hi", o, 1234567.891), "12,34,567.891");
    same("es, four digits", number("es", o, 1234), "1234");
    same("es, five digits", number("es", o, 12345), "12.345");
    same("fr", number("fr", o, 1234.5), "1\u202f234,5");
    same("ar-EG", number("ar-EG", o, 1234.5), "١٬٢٣٤٫٥");
    same("nan", number("en", o, std::nan("")), "NaN");
    o.style = Style::Percent;
    o.max_fraction = 0;
    same("percent, de", number("de", o, 0.256), "26\u00a0%");

    o = {};
    o.style = Style::Currency;
    o.currency = "EUR";
    o.min_fraction = o.max_fraction = 2;
    same("euro, en", number("en", o, -1234.5), "-€1,234.50");
    same("euro, de", number("de", o, 1234.5), "1.234,50\u00a0€");
    same("range, en", range("en", o, 3, 5), "€3.00 – €5.00");
    same("range, de", range("de", o, 3, 5), "3,00–5,00\u00a0€");
    same("range of one", range("en", o, 3, 3), "~€3.00");
    NumberOptions powers;
    powers.notation = Notation::Scientific;
    same("range with exponents, he", range("he", powers, -5, -3), "\u200e-5E0 – 3E0");
    // Direction marks are literals, and literals in a row are one
    NumberOptions marked;
    marked.notation = Notation::Compact;
    marked.style = Style::Currency;
    marked.currency = "EUR";
    Parts parts(true);
    made("he", marked).format(Decimal(-12000.0), parts);
    std::string shown;
    size_t at = 0;
    for (const Parts::Entry& e : parts.list) {
        if (e.part != Part::Literal) shown += std::string(kPartNames[static_cast<size_t>(e.part)]) + "=" + parts.text.substr(at, e.end - at) + " ";
        else shown += "_ ";
        at = e.end;
    }
    same("parts of a text with marks", shown, "_ minusSign=- _ integer=12 compact=K _ currency=€ ");
    o.accounting = true;
    same("accounting", number("en", o, -3), "(€3.00)");
    o.accounting = false;
    o.currency_display = CurrencyDisplay::Code;
    same("code", number("en", o, 3), "EUR\u00a03.00");
#if LIB_INTL_CURRENCIES
    o.currency_display = CurrencyDisplay::Name;
    same("name", number("en", o, 1), "1.00 euros");
    o.min_fraction = o.max_fraction = 0;
    same("name of one", number("en", o, 1), "1 euro");
    same("name, pl", number("pl", o, 5), "5 euro");
#endif

    o = {};
    o.notation = Notation::Compact;
    o.grouping = Grouping::Min2;
    o.type = Digits::Type::More;
    o.max_fraction = 0;
    o.max_significant = 2;
    same("compact, en", number("en", o, 1234), "1.2K");
    same("compact, rounded up", number("en", o, 999999), "1M");
    same("compact, en-IN", number("en-IN", o, 1234567), "12L");
    same("compact, ja", number("ja", o, 12345678), "1235万");
    same("compact, more than the last", number("en", o, 1e16), "10,000T");
    o.compact_width = Width::Long;
    same("compact, long", number("en", o, 1234), "1.2 thousand");
    same("compact, es", number("es", o, 1e6), "1 millón");
    same("compact, es, more", number("es", o, 2e6), "2 millones");

#if LIB_INTL_UNITS
    o = {};
    o.style = Style::Unit;
    o.unit = find_unit("kilometer-per-hour");
    same("unit", number("en", o, 50), "50 km/h");
    o.unit = find_unit("liter-per-day");
    o.unit_width = Width::Long;
    same("unit of two", number("en", o, 2), "2 liters per day");
    o.unit = find_unit("day");
    same("a word for two", number("he", o, 2), "יומיים");
    same("range with a word for two", range("he", o, 1, 2), "1–2 ימים");
    o.unit = find_unit("liter-per-day");
    same("a word for one, divided", number("ar", o, 1), "لتر في اليوم");
    CHECK(!find_unit("foo") && !find_unit("meter-per-foo") && !find_unit("kilometer-per-hour-per-hour"));
#endif

    // Rounding
    const double kValues[] = {2.5, -2.5, 1.5, 0.4, -0.4, 2.51};
    const char* const kRounded[] = {"3 -2 2 1 -0 3", "2 -3 1 0 -1 2", "3 -3 2 1 -1 3", "2 -2 1 0 -0 2", "3 -2 2 0 -0 3", "2 -3 1 0 -0 3", "3 -3 2 0 -0 3", "2 -2 1 0 -0 3", "2 -2 2 0 -0 3"};
    o = {};
    o.max_fraction = 0;
    for (size_t m = 0; m < std::size(kRounded); m++) {
        o.mode = static_cast<Rounding>(m);
        std::string all;
        for (const double v : kValues) all += (all.empty() ? "" : " ") + number("en", o, v);
        same(kRoundingNames[m], all, kRounded[m]);
    }
    o = {};
    o.min_fraction = o.max_fraction = 2;
    o.increment = 25;
    same("increment", number("en", o, 1.37), "1.25");
    same("increment, half", number("en", o, 1.375), "1.50");
    same("increment, carry", number("en", o, 99.9), "100.00");
    Parts big(false);
    made("en", {}).format(Decimal("12345678901234567890.125", false), big);
    same("many digits", big.text, "12,345,678,901,234,567,890.125");

    // Plural forms
    const auto form = [](std::string_view name, const char* integer, const char* fraction, size_t exponent = 0) {
        return kPluralNames[static_cast<size_t>(plural(cardinal_rules(name), Operands(integer, fraction, exponent)))];
    };
    same("plural, en 1", form("en", "1", ""), "one");
    same("plural, en 1.0", form("en", "1", "0"), "other");
    same("plural, ru 22", form("ru", "22", ""), "few");
    same("plural, ru 25", form("ru", "25", ""), "many");
    same("plural, ar 0", form("ar", "0", ""), "zero");
    same("plural, fr 1.5", form("fr", "1", "5"), "one");
    same("plural, fr 1.5 million", form("fr", "1", "5", 6), "many");
    same("plural, pt-PT 0", form("pt-PT", "0", ""), "other");
    same("plural, pt 0", form("pt", "0", ""), "one");
    same("no rule for ordinals", kPluralNames[static_cast<size_t>(made("de", {}).plural_of(Decimal(1.0), ordinal_rules("de")))], "other");
    same("ordinal, en 22", kPluralNames[static_cast<size_t>(plural(ordinal_rules("en-US"), Operands("22", "")))], "two");
    same("plural of a range, de", kPluralNames[static_cast<size_t>(plural_range("de-AT", Plural::Other, Plural::One))], "one");

    // Every locale can write all kinds
    each_text(data::kNames, [](size_t, std::string_view name) {
        for (const Style style : {Style::Decimal, Style::Percent, Style::Currency, Style::Unit})
            for (const Notation notation : {Notation::Standard, Notation::Scientific, Notation::Compact}) {
                NumberOptions all;
                all.style = style;
                all.notation = notation;
                all.currency = "USD";
                all.unit = find_unit("day");
                const std::string text = number(name, all, 1234567);
                CHECK(!text.empty() && text.find("{") == text.npos && utf8::is_valid(text.data(), text.size()));
            }
        return false;
    });
    std::printf("intl: %d checks, %d failed\n", checked, failed);
    return failed != 0;
}
