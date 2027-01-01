// rivr - plural rules of all languages and the English names of units, for Intl
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstddef>
#include <cstdint>
#include <cstdlib>
#include <string>
#include <string_view>

// A number as it is written: "1.50" has i = 1, f = 50, t = 5 and v = 2 (UTS #35, plural operands)
struct PluralOperands {
  uint64_t i = 0, f = 0, t = 0;
  size_t v = 0;
  PluralOperands(std::string_view integer, std::string_view fraction) : i(tail(integer)), f(tail(fraction)), v(fraction.size()) {
    t = f;
    while (t && t % 10 == 0)
      t /= 10;
  }

private:
  // The rules ask for remainders and small values only
  static uint64_t tail(std::string_view digits) {
    constexpr size_t kept = 18;
    uint64_t out = 0;
    bool more = false;
    for (size_t k = 0; k < digits.size(); k++) {
      if (k + kept < digits.size())
        more |= digits[k] != '0';
      else
        out = out * 10 + (uint64_t)(digits[k] - '0');
    }
    return more ? out + 1000000000000000000u : out;
  }
};

struct PluralRule {
  const char* languages;
  const char* rules;  // "one:i=1&v=0;few:n%10=2..4,9|f!=0", without "other"
};

// Unicode CLDR, supplemental/plurals.xml
inline constexpr PluralRule kCardinalRules[] = {
    {"am as bn doi fa gu hi kn kok pcm zu", "one:i=0|n=1"},
    {"ff hy kab", "one:i=0,1"},
    {"ast de en et fi fy gl ia ie io ji lij nl sc sv sw ur yi", "one:i=1&v=0"},
    {"si", "one:n=0,1|i=0&f=1"},
    {"ak bho csw guw ln mg nso pa ti wa", "one:n=0..1"},
    {"tzm", "one:n=0..1|n=11..99"},
    {"af an asa az bal bem bez bg brx ce cgg chr ckb dv ee el eo eu fo fur gsw ha haw hu jgo jmc ka kaj kcg kk kkj kl ks ksb ku ky lb lg "
     "mas mgo ml mn mr nah nb nd ne nn nnh no nr ny nyn om or os pap ps rm rof rwk saq sd sdh seh sn so sq ss ssy st syr ta te teo tig "
     "tk tn tr ts ug uz ve vo vun wae xh xog",
     "one:n=1"},
    {"da", "one:n=1|t!=0&i=0,1"},
    {"is", "one:t=0&i%10=1&i%100!=11|t%10=1&t%100!=11"},
    {"mk", "one:v=0&i%10=1&i%100!=11|f%10=1&f%100!=11"},
    {"ceb fil tl", "one:v=0&i=1,2,3|v=0&i%10!=4,6,9|v!=0&f%10!=4,6,9"},
    {"lv prg", "zero:n%10=0|n%100=11..19|v=2&f%100=11..19;one:n%10=1&n%100!=11|v=2&f%10=1&f%100!=11|v!=2&f%10=1"},
    {"lag", "zero:n=0;one:i=0,1&n!=0"},
    {"blo ksh", "zero:n=0;one:n=1"},
    {"he iw", "one:i=1&v=0|i=0&v!=0;two:i=2&v=0"},
    {"iu naq sat se sma smi smj smn sms", "one:n=1;two:n=2"},
    {"shi", "one:i=0|n=1;few:n=2..10"},
    {"mo ro", "one:i=1&v=0;few:v!=0|n=0|n!=1&n%100=1..19"},
    {"bs hr sh sr", "one:v=0&i%10=1&i%100!=11|f%10=1&f%100!=11;few:v=0&i%10=2..4&i%100!=12..14|f%10=2..4&f%100!=12..14"},
    {"fr", "one:i=0,1;many:i!=0&i%1000000=0&v=0"},
    {"pt", "one:i=0..1;many:i!=0&i%1000000=0&v=0"},
    {"ca it lld pt-PT scn vec", "one:i=1&v=0;many:i!=0&i%1000000=0&v=0"},
    {"es", "one:n=1;many:i!=0&i%1000000=0&v=0"},
    {"gd", "one:n=1,11;two:n=2,12;few:n=3..10,13..19"},
    {"sl", "one:v=0&i%100=1;two:v=0&i%100=2;few:v=0&i%100=3..4|v!=0"},
    {"dsb hsb", "one:v=0&i%100=1|f%100=1;two:v=0&i%100=2|f%100=2;few:v=0&i%100=3..4|f%100=3..4"},
    {"cs sk", "one:i=1&v=0;few:i=2..4&v=0;many:v!=0"},
    {"pl", "one:i=1&v=0;few:v=0&i%10=2..4&i%100!=12..14;many:v=0&i!=1&i%10=0..1|v=0&i%10=5..9|v=0&i%100=12..14"},
    {"be", "one:n%10=1&n%100!=11;few:n%10=2..4&n%100!=12..14;many:n%10=0|n%10=5..9|n%100=11..14"},
    {"lt", "one:n%10=1&n%100!=11..19;few:n%10=2..9&n%100!=11..19;many:f!=0"},
    {"ru uk", "one:v=0&i%10=1&i%100!=11;few:v=0&i%10=2..4&i%100!=12..14;many:v=0&i%10=0|v=0&i%10=5..9|v=0&i%100=11..14"},
    {"br", "one:n%10=1&n%100!=11,71,91;two:n%10=2&n%100!=12,72,92;few:n%10=3..4,9&n%100!=10..19,70..79,90..99;many:n!=0&n%1000000=0"},
    {"mt", "one:n=1;two:n=2;few:n=0|n%100=3..10;many:n%100=11..19"},
    {"ga", "one:n=1;two:n=2;few:n=3..6;many:n=7..10"},
    {"gv", "one:v=0&i%10=1;two:v=0&i%10=2;few:v=0&i%100=0,20,40,60,80;many:v!=0"},
    {"kw", "zero:n=0;one:n=1;two:n%100=2,22,42,62,82|n%1000=0&n%100000=1000..20000,40000,60000,80000|n!=0&n%1000000=100000;"
           "few:n%100=3,23,43,63,83;many:n!=1&n%100=1,21,41,61,81"},
    {"ar ars", "zero:n=0;one:n=1;two:n=2;few:n%100=3..10;many:n%100=11..99"},
    {"cy", "zero:n=0;one:n=1;two:n=2;few:n=3;many:n=6"},
};

// Unicode CLDR, supplemental/ordinals.xml
inline constexpr PluralRule kOrdinalRules[] = {
    {"sv", "one:n%10=1,2&n%100!=11,12"},
    {"bal fil fr ga hy lo mo ms ro tl vi", "one:n=1"},
    {"hu", "one:n=1,5"},
    {"ne", "one:n=1..4"},
    {"be", "few:n%10=2,3&n%100!=12,13"},
    {"uk", "few:n%10=3&n%100!=13"},
    {"tk", "few:n%10=6,9|n=10"},
    {"kk", "many:n%10=6|n%10=9|n%10=0&n!=0"},
    {"it lld sc scn vec", "many:n=11,8,80,800"},
    {"lij", "many:n=11,8,80..89,800..899"},
    {"ka", "one:i=1;many:i=0|i%100=2..20,40,60,80"},
    {"sq", "one:n=1;many:n%10=4&n%100!=14"},
    {"kw", "one:n=1..4|n%100=1..4,21..24,41..44,61..64,81..84;many:n=5|n%100=5"},
    {"en", "one:n%10=1&n%100!=11;two:n%10=2&n%100!=12;few:n%10=3&n%100!=13"},
    {"kok mr", "one:n=1;two:n=2,3;few:n=4"},
    {"gd", "one:n=1,11;two:n=2,12;few:n=3,13"},
    {"ca", "one:n=1,3;two:n=2;few:n=4"},
    {"mk", "one:i%10=1&i%100!=11;two:i%10=2&i%100!=12;many:i%10=7,8&i%100!=17,18"},
    {"az", "one:i%10=1,2,5,7,8|i%100=20,50,70,80;few:i%10=3,4|i%1000=100,200,300,400,500,600,700,800,900;many:i=0|i%10=6|i%100=40,60,90"},
    {"gu hi", "one:n=1;two:n=2,3;few:n=4;many:n=6"},
    {"as bn", "one:n=1,5,7,8,9,10;two:n=2,3;few:n=4;many:n=6"},
    {"or", "one:n=1,5,7..9;two:n=2,3;few:n=4;many:n=6"},
    {"blo", "zero:i=0;one:i=1;few:i=2,3,4,5,6"},
    {"cy", "zero:n=0,7,8,9;one:n=1;two:n=2;few:n=3,4;many:n=5,6"},
};

[[gnu::cold]] inline bool intlListHas(std::string_view list, std::string_view word) {
  for (size_t at = 0; !word.empty() && (at = list.find(word, at)) != std::string_view::npos; at += word.size()) {
    const size_t end = at + word.size();
    if ((at == 0 || list[at - 1] == ' ') && (end == list.size() || list[end] == ' '))
      return true;
  }
  return false;
}

// The rules of a language, "" if all its numbers are "other"
[[gnu::cold]] inline std::string_view pluralRules(std::string_view language, std::string_view region, bool ordinal) {
  const std::string whole = std::string(language) + "-" + std::string(region);
  const auto search = [&](const auto& table) -> std::string_view {
    for (const std::string_view name : {std::string_view(whole), language})
      for (const PluralRule& r : table)
        if (intlListHas(r.languages, name))
          return r.rules;
    return {};
  };
  return ordinal ? search(kOrdinalRules) : search(kCardinalRules);
}

[[gnu::cold]] inline bool pluralRelation(std::string_view rel, const PluralOperands& op) {
  const auto number = [&] {
    uint64_t out = 0;
    for (; !rel.empty() && rel[0] >= '0' && rel[0] <= '9'; rel.remove_prefix(1))
      out = out * 10 + (uint64_t)(rel[0] - '0');
    return out;
  };
  const char name = rel[0];
  uint64_t val = name == 'f' ? op.f : name == 't' ? op.t : name == 'v' ? op.v : op.i;
  rel.remove_prefix(1);
  if (rel[0] == '%') {
    rel.remove_prefix(1);
    val %= number();
  }
  const bool negate = rel[0] == '!';
  rel.remove_prefix(negate ? 2 : 1);
  bool in = false;
  for (;;) {
    const uint64_t first = number();
    uint64_t last = first;
    if (rel.substr(0, 2) == "..") {
      rel.remove_prefix(2);
      last = number();
    }
    in |= val >= first && val <= last;
    if (rel.empty())
      break;
    rel.remove_prefix(1);
  }
  return (in && !(name == 'n' && op.t)) != negate; // n is equal to no whole number if it has a fraction
}

// Calls f(part) for the parts of `text` until one gives true
template <typename F>
bool intlAnyPart(std::string_view text, char sep, F&& f) {
  while (!text.empty()) {
    const size_t end = text.find(sep);
    if (f(text.substr(0, end)))
      return true;
    text.remove_prefix(end == std::string_view::npos ? text.size() : end + 1);
  }
  return false;
}

[[gnu::cold]] inline std::string_view pluralCategory(std::string_view rules, const PluralOperands& op) {
  std::string_view out = "other";
  intlAnyPart(rules, ';', [&](std::string_view rule) {
    const size_t colon = rule.find(':');
    const bool hit = intlAnyPart(rule.substr(colon + 1), '|', [&](std::string_view all) {
      return !intlAnyPart(all, '&', [&](std::string_view rel) { return !pluralRelation(rel, op); });
    });
    if (hit)
      out = rule.substr(0, colon);
    return hit;
  });
  return out;
}

// The units that ECMA-402 knows, with their names in English (CLDR): a number is put in front
struct IntlUnit {
  const char *name, *one, *other, *narrow, *longOne, *longOther;
};
inline constexpr IntlUnit kIntlUnits[] = {
    {"acre", " ac", " ac", "ac", " acre", " acres"},
    {"bit", " bit", " bit", "bit", " bit", " bits"},
    {"byte", " byte", " byte", "B", " byte", " bytes"},
    {"celsius", "°C", "°C", "°C", " degree Celsius", " degrees Celsius"},
    {"centimeter", " cm", " cm", "cm", " centimeter", " centimeters"},
    {"day", " day", " days", "d", " day", " days"},
    {"degree", " deg", " deg", "°", " degree", " degrees"},
    {"fahrenheit", "°F", "°F", "°", " degree Fahrenheit", " degrees Fahrenheit"},
    {"fluid-ounce", " fl oz", " fl oz", "fl oz", " fluid ounce", " fluid ounces"},
    {"foot", " ft", " ft", "′", " foot", " feet"},
    {"gallon", " gal", " gal", "gal", " gallon", " gallons"},
    {"gigabit", " Gb", " Gb", "Gb", " gigabit", " gigabits"},
    {"gigabyte", " GB", " GB", "GB", " gigabyte", " gigabytes"},
    {"gram", " g", " g", "g", " gram", " grams"},
    {"hectare", " ha", " ha", "ha", " hectare", " hectares"},
    {"hour", " hr", " hr", "h", " hour", " hours"},
    {"inch", " in", " in", "″", " inch", " inches"},
    {"kilobit", " kb", " kb", "kb", " kilobit", " kilobits"},
    {"kilobyte", " kB", " kB", "kB", " kilobyte", " kilobytes"},
    {"kilogram", " kg", " kg", "kg", " kilogram", " kilograms"},
    {"kilometer", " km", " km", "km", " kilometer", " kilometers"},
    {"liter", " L", " L", "L", " liter", " liters"},
    {"megabit", " Mb", " Mb", "Mb", " megabit", " megabits"},
    {"megabyte", " MB", " MB", "MB", " megabyte", " megabytes"},
    {"meter", " m", " m", "m", " meter", " meters"},
    {"microsecond", " μs", " μs", "μs", " microsecond", " microseconds"},
    {"mile", " mi", " mi", "mi", " mile", " miles"},
    {"mile-scandinavian", " smi", " smi", "smi", " mile-scandinavian", " miles-scandinavian"},
    {"milliliter", " mL", " mL", "mL", " milliliter", " milliliters"},
    {"millimeter", " mm", " mm", "mm", " millimeter", " millimeters"},
    {"millisecond", " ms", " ms", "ms", " millisecond", " milliseconds"},
    {"minute", " min", " min", "m", " minute", " minutes"},
    {"month", " mth", " mths", "m", " month", " months"},
    {"nanosecond", " ns", " ns", "ns", " nanosecond", " nanoseconds"},
    {"ounce", " oz", " oz", "oz", " ounce", " ounces"},
    {"percent", "%", "%", "%", " percent", " percent"},
    {"petabyte", " PB", " PB", "PB", " petabyte", " petabytes"},
    {"pound", " lb", " lb", "#", " pound", " pounds"},
    {"second", " sec", " sec", "s", " second", " seconds"},
    {"stone", " st", " st", "st", " stone", " stones"},
    {"terabit", " Tb", " Tb", "Tb", " terabit", " terabits"},
    {"terabyte", " TB", " TB", "TB", " terabyte", " terabytes"},
    {"week", " wk", " wks", "w", " week", " weeks"},
    {"yard", " yd", " yd", "yd", " yard", " yards"},
    {"year", " yr", " yrs", "y", " year", " years"},
};

// Those that are written in another way behind "/"
struct IntlPerUnit {
  const char *name, *shortName, *narrow;
};
inline constexpr IntlPerUnit kIntlPerUnits[] = {
    {"day", "d", "d"}, {"foot", "ft", "ft"}, {"gallon", "gal US", "gal"}, {"hour", "h", "h"}, {"inch", "in", "in"}, {"minute", "min", "min"},
    {"month", "m", "m"}, {"pound", "lb", "lb"}, {"second", "s", "s"}, {"week", "w", "w"}, {"year", "y", "y"}};

[[gnu::cold]] inline const IntlUnit* intlUnit(std::string_view name) {
  for (const IntlUnit& u : kIntlUnits)
    if (name == u.name)
      return &u;
  return nullptr;
}
