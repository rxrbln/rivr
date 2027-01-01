#!/usr/bin/env python3
# Makes lib/intl/data/ from the locale data of Unicode CLDR that ICU has in source/data/in/icudt*l.dat
# Copyright (C) 2027 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"""make-intl.py DIR            writes the files
make-intl.py --check [DIR]  fails if a file was changed by hand, or with DIR if it is not what DIR gives

DIR is icu/source of an unpacked ICU, or its directory data/in."""
import functools
import hashlib
import re
import sys
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
from icudata import Alias, Package

OUT = Path(__file__).resolve().parent.parent / "lib/intl/data"
FORMS = {"zero": "0", "one": "1", "two": "2", "few": "3", "many": "4", "1": "="}
WIDTHS = ["units", "unitsShort", "unitsNarrow"]
# ECMA-402, table 2: the simple units that are sanctioned for use
UNITS = """acre bit byte celsius centimeter day degree fahrenheit fluid-ounce foot gallon gigabit gigabyte gram hectare hour inch kilobit
    kilobyte kilogram kilometer liter megabit megabyte meter microsecond mile mile-scandinavian milliliter millimeter millisecond minute month
    nanosecond ounce percent petabyte pound second stone terabit terabyte week yard year""".split()
SYMBOLS = ["decimal", "group", "minusSign", "plusSign", "percentSign", "exponential", "infinity", "nan", "approximatelySign", "currencyDecimal",
           "currencyGroup"]
PATTERNS = ["decimalFormat", "percentFormat", "currencyFormat", "accountingFormat"]
COMPACT = [("patternsShort", "decimalFormat"), ("patternsLong", "decimalFormat"), ("patternsShort", "currencyFormat")]


def forms(get, names):
    """The texts for the plural forms in one: that of `other`, then those that differ, each after \\1 and its sign"""
    other = get("other")
    if other is None:
        return None
    return other + "".join("\1" + FORMS[n] + t for n in names if n != "other" for t in [get(n)] if t is not None and t != other)


class Locales:
    """The bundles of ICU with the inheritance of CLDR, for the languages whose data is complete"""

    def __init__(self, package):
        self.p = package
        self.index = package.get("", "res_index")
        self.version = self.index["CLDRVersion"]
        self.parents = {"root": None}
        everything = package.names("")
        aliases = {n for n in everything if "%%ALIAS" in package.get("", n)}
        full = {n for n in everything if self.complete(n)}
        chosen = {"root"}
        for name in everything - aliases:
            chain = self.chain(name)
            if full & set(chain):
                chosen |= set(chain)
        self.names = sorted(chosen, key=self.tag)
        self.number = {n: i for i, n in enumerate(self.names)}
        self.languages = ["root"] + sorted({n.split("_")[0] for n in chosen} - {"root"})
        # Other names: the old ones, and those without the script (ECMA-402 9.1: zh-TW for zh-Hant-TW)
        self.others = {n: self.end(n) for n in aliases if self.end(n) in chosen}
        for name in self.names:
            parts = name.split("_")
            if len(parts) == 3 and len(parts[1]) == 4:
                short = f"{parts[0]}_{parts[2]}"
                if short not in chosen and short not in self.others and parts[0] in self.chain(name):
                    self.others[short] = name

    @staticmethod
    def tag(name):
        return name.replace("_", "-")

    def complete(self, name):
        """ICU does not say what CLDR's level of coverage is: nearly all regions and languages have a name"""
        count = lambda tree, path: len(self.own(tree, name, (path,)) or ())
        return count("region/", "Countries") >= 230 and count("lang/", "Languages") >= 150

    def end(self, name):
        while "%%ALIAS" in self.p.get("", name):
            name = self.p.get("", name)["%%ALIAS"]
        return name

    def parent(self, name):
        if name not in self.parents:
            bundle = self.p.get("", name) if self.p.has("", name) else {}
            up = bundle.get("%%Parent") or (name.rsplit("_", 1)[0] if "_" in name else "root")
            self.parents[name] = self.end(up) if self.p.has("", up) else up
        return self.parents[name]

    def chain(self, name):
        out = []
        while name:
            out.append(name)
            name = self.parent(name)
        return out

    def own(self, tree, name, path):
        """What the bundle itself has, or the alias on the way with the rest of the path"""
        if not self.p.has(tree, name):
            return None
        value = self.p.get(tree, name)
        for i, key in enumerate(path):
            if isinstance(value, Alias):
                return Alias("/".join([value, *path[i:]]))
            if not isinstance(value, dict) or key not in value:
                return None
            value = value[key]
        return value

    @functools.lru_cache(maxsize=1 << 16)
    def table(self, tree, name, *path):
        """A table with all that it inherits; the tables in it are only those of the nearest locale"""
        out = {}
        for n in self.chain(name):
            value = self.own(tree, n, path)
            if isinstance(value, Alias):
                _, where, *path = value.split("/")
                if where != "LOCALE":
                    raise SystemExit(f"alias {value} is not known")
                return {**self.table(tree, name, *path), **out}
            if isinstance(value, dict):
                out = {**value, **out}
        return out

    def find(self, tree, name, *path):
        """The value that a locale has, or inherits"""
        value = self.table(tree, name, *path[:-1]).get(path[-1])
        return self.find(tree, name, *value.split("/")[2:]) if isinstance(value, Alias) else value

    def forms(self, tree, name, *path):
        return forms(self.table(tree, name, *path).get, FORMS)


class Area:
    """One header of data: for each language a block of the texts that a locale does not have from its parent"""

    def __init__(self, name, about, locales):
        self.name, self.about, self.locales, self.values, self.constants = name, about, locales, {}, []

    def add(self, name, key, value):
        if value is not None:
            self.values.setdefault(name, {})[key] = value

    def reduce(self, fallback=lambda get, key: None):
        """Leaves out what the lookup finds without it; `fallback` says what the reader does if no parent has the key"""
        kept = {}
        for name in sorted(self.values, key=lambda n: len(self.locales.chain(n))):
            above = self.locales.chain(name)[1:]

            def seen(key, own=None):
                for n in ([own] if own else []) + above:
                    if key in kept.get(n, ()):
                        return kept[n][key]
                return fallback(lambda k: seen(k, name), key)
            kept[name] = {}
            for key, value in sorted(self.values[name].items(), key=lambda kv: self.order(kv[0])):
                if seen(key) != value:
                    kept[name][key] = value
        self.values = kept
        return self

    order = staticmethod(lambda key: key)

    def blocks(self):
        """(language, number of entries, bytes): number of the locale and of its entries, each with the distance of the key and its text"""
        for language in self.locales.languages:
            out, count = bytearray(), 0
            for name in self.locales.names:
                entries = self.values.get(name)
                if name.split("_")[0] != language or not entries:
                    continue
                out += number(self.locales.number[name]) + number(len(entries))
                last = -1
                for key in sorted(entries):
                    out += number(key - last - 1) + entries[key].encode() + b"\0"
                    last = key
                count += len(entries)
            yield language, count, bytes(out)


def number(n):
    """7 bits in each byte, the low ones first; all but the last with the high bit"""
    out = bytearray()
    while n > 0x7f:
        out.append(n & 0x7f | 0x80)
        n >>= 7
    out.append(n)
    return bytes(out)


def deflate(data):
    best = None
    for strategy in (zlib.Z_DEFAULT_STRATEGY, zlib.Z_FILTERED):
        for memory in (8, 9):
            c = zlib.compressobj(9, zlib.DEFLATED, -15, memory, strategy)
            packed = c.compress(data) + c.flush()
            if best is None or len(packed) < len(best):
                best = packed
    return best


def numbers(locales):
    a = Area("numbers", "Symbols and patterns of numbers, and the signs of currencies", locales)
    p = locales.p
    table = p.get("", "numberingSystems")["numberingSystems"]
    a.systems = {n: t["desc"] for n, t in table.items() if not t["algorithmic"] and t["radix"] == 10 and len(t["desc"]) == 10}
    path = lambda system, item: ("NumberElements", system, *item)
    items = [("symbols", s) for s in SYMBOLS] + [("patterns", s) for s in PATTERNS] + [("miscPatterns", "range")]
    per = len(items) + len(COMPACT)
    # Those with texts of their own in one of the locales; the others write as latn
    with_data = ["latn"] + sorted({s for n in locales.names for s, t in (locales.own("", n, ("NumberElements",)) or {}).items()
                                   if s in a.systems and s != "latn" and any(isinstance(x, dict) for x in t.values())})
    for name in locales.names:
        a.add(name, 0, locales.find("", name, "NumberElements", "default"))
        a.add(name, 1, str(locales.find("", name, "NumberElements", "minimumGroupingDigits")))
        for s, system in enumerate(with_data):
            # Without data of its own a system has the texts of latn
            if s and not any(isinstance(x, dict) for n in locales.chain(name)
                             for x in (locales.own("", n, ("NumberElements", system)) or {}).values()):
                continue
            for i, item in enumerate(items):
                a.add(name, 2 + s * per + i, locales.find("", name, *path(system, item)))
            for i, item in enumerate(COMPACT):
                of = locales.table("", name, *path(system, item))
                if of:
                    # Numbers without a pattern of their own are written out, like those with the pattern 0
                    powers = ["1" + "0" * n for n in range(3, max(map(len, of)))]
                    a.add(name, 2 + s * per + len(items) + i,
                          "\2".join(locales.forms("", name, *path(system, item), n) if n in of else "0" for n in powers))
    first = 2 + len(with_data) * per
    a.currencies = sorted({c for n in locales.names for c in (locales.own("curr/", n, ("Currencies",)) or ())})
    for name in locales.names:
        for i, code in enumerate(a.currencies):
            both = locales.find("curr/", name, "Currencies", code)
            sign = both[0] if both else code
            a.add(name, first + 2 * i, sign)
            a.add(name, first + 2 * i + 1, locales.find("curr/", name, "Currencies%narrow", code) or sign)

    def fallback(get, key):
        if key >= first:
            return a.currencies[(key - first) // 2] if (key - first) % 2 == 0 else get(key - 1)
        return get(2 + (key - 2) % per) if key >= 2 + per else None
    a.reduce(fallback)
    a.constants = [("kDefaultSystem", 0), ("kMinimumGrouping", 1), ("kOfSystem", 2)]
    a.item_names = [i[1][:1].upper() + i[1][1:] for i in items] + ["ShortDecimal", "LongDecimal", "ShortCurrency"]
    a.constants += [("kItems", per), ("kOfCurrency", first)]
    a.order_of_systems = with_data + sorted(set(a.systems) - set(with_data))
    a.with_data = len(with_data)
    meta = p.get("curr/", "supplementalData")["CurrencyMeta"]
    a.digits = [meta.get(c, meta["DEFAULT"])[0] for c in a.currencies]
    return a


def currencies(locales, codes):
    a = Area("currencies", "Names of currencies", locales)
    for name in locales.names:
        a.add(name, 0, locales.forms("curr/", name, "CurrencyUnitPatterns"))
        for i, code in enumerate(codes):
            both = locales.find("curr/", name, "Currencies", code)
            plural = locales.forms("curr/", name, "CurrencyPlurals", code)
            title = both[1] if both else code
            a.add(name, 1 + i, title if plural in (None, title) else plural + "\2" + title)
    a.reduce(lambda get, key: codes[key - 1] if key else None)
    return a


def units(locales):
    a = Area("units", "Units with a number", locales)
    where = {}
    for category, table in locales.p.get("unit/", "root")["unitsShort"].items():
        if isinstance(table, dict):
            for unit in table:
                parts = unit.split("-per-")
                if all(part in UNITS for part in parts):
                    where[unit] = (category, unit)
    if set(UNITS) - set(where):
        raise SystemExit(f"no data for {set(UNITS) - set(where)}")
    a.names = UNITS + sorted(set(where) - set(UNITS))
    for name in locales.names:
        for w, width in enumerate(WIDTHS):
            a.add(name, w, locales.find("unit/", name, width, "compound", "per"))
            for i, unit in enumerate(a.names):
                text = locales.forms("unit/", name, width, *where[unit])
                per = locales.find("unit/", name, width, *where[unit], "per")
                if text is None:
                    raise SystemExit(f"{name}: no {unit}")
                a.add(name, 3 + 3 * i + w, text + ("\2" + per if per else ""))
    a.reduce()
    return a


def plurals(locales):
    data, out = locales.p.get("", "plurals"), {}

    def rule(text):
        text = text.split("@")[0].strip()
        text = re.sub(r"\s*(!?=|%|,|\.\.)\s*", r"\1", text)
        text = text.replace(" and ", "&").replace(" or ", "|").replace(" ", "")
        if not re.fullmatch(r"[nivftcew%0-9=!,.&|]+", text):
            raise SystemExit(f"plural rule {text}")
        return text.replace("c", "e")
    rules = {n: ";".join(f"{f}:{rule(t[f])}" for f in ("zero", "one", "two", "few", "many") if f in t) for n, t in data["rules"].items()}
    for kind in ("locales", "locales_ordinals"):
        by = {}
        for language, name in data[kind].items():
            by.setdefault(rules[name] if name else "", []).append(Locales.tag(language))
        out[kind] = sorted((" ".join(sorted(v)), r) for r, v in by.items() if r)
    ranges, by = locales.p.get("", "pluralRanges"), {}
    signs = {**FORMS, "other": "5"}
    for language, name in ranges["locales"].items():
        by.setdefault("".join(signs[f] for row in ranges["rules"][name] for f in row), []).append(language)
    out["ranges"] = sorted((" ".join(sorted(v)), r) for r, v in by.items())
    return out


class Trie:
    """The values by their keys of ICU's BytesTrie (common/unicode/bytestrie.h)"""

    def __init__(self, data):
        self.data, self.values = data, {}
        self.walk(0, b"")

    def more(self, at, n):
        return int.from_bytes(self.data[at:at + n], "big"), at + n

    def value(self, at):
        lead, final = self.data[at] >> 1, self.data[at] & 1
        for most, least, n in ((0x51, 0x10, 0), (0x6c, 0x51, 1), (0x7e, 0x6c, 2), (0x7f, 0x7e, 3), (0x80, 0x7f, 4)):
            if lead < most:
                low, at = self.more(at + 1, n)
                return (lead - least) << 8 * n | low, at, final

    def delta(self, at):
        """The place that a distance leads to, and the one behind the distance"""
        lead = self.data[at]
        for most, least, n in ((0xc0, 0, 0), (0xf0, 0xc0, 1), (0xfe, 0xf0, 2), (0xff, 0xfe, 3), (0x100, 0xff, 4)):
            if lead < most:
                low, at = self.more(at + 1, n)
                return at + ((lead - least) << 8 * n | low), at

    def walk(self, at, key):
        while True:
            node = self.data[at]
            if node < 0x10:
                n, at = (self.data[at + 1], at + 2) if node == 0 else (node, at + 1)
                return self.branch(at, n + 1, key)
            if node < 0x20:
                n = node - 0xf
                key += self.data[at + 1:at + 1 + n]
                at += 1 + n
                continue
            self.values[key], at, final = self.value(at)
            if final:
                return

    def branch(self, at, n, key):
        while n > 5:
            less, after = self.delta(at + 1)
            self.branch(less, n >> 1, key)
            at, n = after, n - (n >> 1)
        for _ in range(n - 1):
            byte = self.data[at:at + 1]
            value, at, final = self.value(at + 1)
            if final:
                self.values[key + byte] = value
            else:
                self.walk(at + value, key + byte)
        self.walk(at + 1, key + self.data[at:at + 1])


def subtags(package, scripts):
    """Rules "key\2value": = for likely subtags, and for old names l (language), s (script), r (region), v (variant), u (values of -u-)"""
    likely = package.get("", "langInfo")["likely"]
    rules = {}

    def tag(n):
        """LikelySubtags::initLikelyData (common/loclikelysubtags.cpp): script, region in base 27 or UN M.49, language in base 27"""
        letters = lambda v, count: "".join(chr(0x60 + v // 27 ** i % 27) for i in range(count) if v // 27 ** i % 27)
        language, region = n & 0xffffff, (n & 0xffffff) // 27 ** 3
        return "-".join([letters(language % 27 ** 3, 3), scripts[n >> 24 & 0xff], likely["m49"][region] if region < 27 else letters(region, 2).upper()])
    for key, value in Trie(likely["trie"]).values.items():
        parts = [""]
        for byte in key: # the last letter of each part has the high bit
            parts[-1] += chr(byte & 0x7f)
            if byte & 0x80 or parts[-1] == "*":
                parts.append("")
        parts.pop()
        if likely["lsrnum"][value] in (0, 1): # "go on", 1: with the region
            skip = likely["lsrnum"][value] == 1
            if skip:
                rules["=" + "-".join(parts)] = None
            continue
        known = tag(likely["lsrnum"][value])
        rules["=" + "-".join(parts)] = known.removeprefix(parts[0])
    for key in [k for k, v in rules.items() if v is None]:
        del rules[key]
        for other in [k for k in rules if k.startswith(key + "-")]:
            rules[key + "-*" + other[len(key):]] = rules.pop(other)

    alias = package.get("", "metadata")["alias"]
    plain = lambda s: s.replace("_", "-")
    for old, new in alias["language"].items():
        if "_x_" not in new["replacement"]:
            rules["l" + plain(old).lower()] = plain(new["replacement"])
    for kind, letter in (("script", "s"), ("territory", "r"), ("variant", "v")):
        for old, new in alias[kind].items():
            rules[letter + old] = new["replacement"]
    types = package.get("", "keyTypeData")
    for key, values in types["typeMap"].items():
        short = types["keyMap"][key] or key
        if key != "timezone": # those of zones come with their names
            for old, new in values.items():
                if new and old != new:
                    rules[f"u{short}-{old}"] = new
    for old, new in types["bcpTypeAlias"]["ca"].items():
        rules[f"uca-{old}"] = new
    zones = package.get("", "timezoneTypes")
    for old, new in zones["bcpTypeAlias"]["tz"].items():
        rules[f"utz-{old}"] = new
    for old, new in alias["subdivision"].items():
        for key in ("rg", "sd"):
            rules[f"u{key}-{old}"] = new["replacement"].split()[0]
    return sorted((k + "\2" + v for k, v in rules.items()), key=str.encode)


# --- C++ ---


def quoted(text):
    """A string literal; bytes outside of ASCII in octal, which takes no more than three digits"""
    out = "".join(chr(b) if 0x20 <= b < 0x7f and b not in b'"\\?' else f"\\{b:03o}" for b in text.encode())
    return f'"{out}"'


def rows(items, width=150, indent="    "):
    out, line = [], indent
    for item in items:
        if len(line) + len(item) + 2 > width and line.strip():
            out.append(line.rstrip())
            line = indent
        line += item + ", "
    return "\n".join(out + [line.rstrip()])


def texts(name, strings):
    """Many short texts as one literal, each with \\0 behind it"""
    joined, line, lines = "".join(s + "\0" for s in strings), "", []
    for i in range(0, len(joined), 120):
        lines.append("    " + quoted(joined[i:i + 120]))
    return f"inline constexpr char {name}[] =\n" + "\n".join(lines) + ";\n"


def header(name, about, version, body, includes=""):
    upper = f"LIB_INTL_DATA_{name.upper()}_H"
    text = f"""// The data: Copyright © 1991-2026 Unicode, Inc., see LICENSE

#ifndef {upper}
#define {upper}

#include <cstdint>
{includes}
namespace intl::data {{

{body.strip()}

}} // namespace intl::data

#endif
"""
    return f"""// {about} (Unicode CLDR {version})
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only AND Unicode-3.0
// Made by scripts/make-intl.py, do not edit. SHA-256 of all that follows this line: {hashlib.sha256(text.encode()).hexdigest()}
{text}"""


def area_text(area):
    """The blocks packed with DEFLATE, in words of 64 bits whose low byte is the first one"""
    packed, table, raw = bytearray(), [], 0
    for _, count, data in area.blocks():
        table.append(f"{{{len(packed)}, {len(data)}, {count}}}")
        raw += len(data)
        if data:
            packed += deflate(data)
    table.append(f"{{{len(packed)}, 0, 0}}")
    area.size = (raw, len(packed))
    packed += bytes(-len(packed) % 8)
    words = [f"0x{int.from_bytes(packed[i:i + 8], 'little'):x}" for i in range(0, len(packed), 8)]
    title = area.name.capitalize()
    return (f"inline constexpr Block k{title}Blocks[] = {{\n{rows(table)}\n}};\ninline constexpr uint64_t k{title}Packed[] = {{\n{rows(words)}\n}};\n")


def keys_text(area, prefix):
    return "".join(f"inline constexpr uint16_t {name.replace('k', 'k' + prefix, 1)} = {value};\n" for name, value in area.constants)


def files(package, scripts):
    locales = Locales(package)
    version, out, sizes = locales.version, {}, {}
    put = lambda name, about, body, includes="": out.__setitem__(name + ".h", header(name, about, version, body, includes))
    block = '\n#include "../block.h"\n'

    names = sorted([(locales.tag(n), i) for n, i in locales.number.items()] + [(locales.tag(n), locales.number[o]) for n, o in locales.others.items()])
    body = "// All names of locales in the order of their bytes, and the number of the locale that each stands for\n"
    body += texts("kNames", [n for n, _ in names])
    body += f"inline constexpr uint16_t kLocaleOfName[] = {{\n{rows(str(i) for _, i in names)}\n}};\n\n"
    body += "// What a locale does not have itself it has from its parent; the one of no language is its own\n"
    body += "struct Locale {\n    uint16_t parent;\n    uint8_t  block; // of its language in each area\n};\n"
    each = [f"{{{locales.number[locales.parent(n) or n]}, {locales.languages.index(n.split('_')[0])}}}" for n in locales.names]
    body += f"inline constexpr Locale kLocales[] = {{\n{rows(each)}\n}};\n"
    body += f"inline constexpr uint16_t kRoot = {locales.number['root']};\ninline constexpr uint16_t kLanguages = {len(locales.languages)};\n"
    put("locales", f"The {len(locales.names)} locales", body)

    table, body = plurals(locales), "struct Rules {\n    const char* languages;\n    const char* rules; // \"one:i=1&v=0;few:n%10=2..4,9|f!=0\", without `other`\n};\n"
    for name, kind in (("kCardinal", "locales"), ("kOrdinal", "locales_ordinals")):
        body += f"inline constexpr Rules {name}[] = {{\n" + "".join(f"    {{{quoted(a)}, {quoted(b)}}},\n" for a, b in table[kind]) + "};\n"
    body += "// For the forms of the two ends of a range that of the whole: three signs each, 0 to 5 for zero, one, two, few, many, other\n"
    body += "inline constexpr Rules kRanges[] = {\n" + "".join(f"    {{{quoted(a)}, {quoted(b)}}},\n" for a, b in table["ranges"]) + "};\n"
    put("plurals", "Rules for plural forms", body)

    n = numbers(locales)
    body = keys_text(n, "Number")
    body += "enum class NumberItem : uint8_t { " + ", ".join(n.item_names) + " };\n\n"
    body += f"// Numbering systems with ten digits; the first {n.with_data} have texts of their own\nstruct System {{\n    char        name[9];\n    const char* digits;\n}};\n"
    body += "inline constexpr System kSystems[] = {\n" + rows(f"{{{quoted(s)}, {quoted(n.systems[s])}}}" for s in n.order_of_systems) + "\n};\n"
    body += f"inline constexpr uint16_t kSystemsWithData = {n.with_data};\n\n// The codes of all currencies in their order, and the digits of each after the point\n"
    joined = "".join(n.currencies)
    body += "inline constexpr char kCurrencies[] =\n" + "\n".join("    " + quoted(joined[i:i + 120]) for i in range(0, len(joined), 120)) + ";\n"
    body += "inline constexpr char kCurrencyDigits[] =\n    " + quoted("".join(map(str, n.digits))) + ";\n\n"
    u = units(locales)
    body += "// The units that ECMA-402 knows, and behind them those of two that have their own texts\n"
    body += texts("kUnits", u.names) + f"inline constexpr uint16_t kSimpleUnits = {len(UNITS)};\n\n" + area_text(n)
    put("numbers", n.about, body, block)
    sizes["numbers"] = n.size

    c = currencies(locales, n.currencies)
    put("currencies", c.about, "// 0 is the pattern for a number with a name, behind it the currencies in the order of kCurrencies\n" + area_text(c), block)
    put("units", u.about, "// For each width (long, short, narrow) the pattern for \"A per B\", behind it the units in the order of kUnits\n" + area_text(u), block)
    sizes.update(currencies=c.size, units=u.size)
    t = Area("subtags", "Likely subtags, and old names of subtags", locales)
    t.blocks = lambda texts=subtags(package, scripts): [(None, len(texts), number(0) + number(len(texts)) + b"".join(b"\0" + s.encode() + b"\0" for s in texts))]
    put("subtags", t.about, area_text(t), block)
    sizes["subtags"] = t.size
    return out, sizes, locales


def main(args):
    check = args[:1] == ["--check"]
    args = args[check:]
    if len(args) > 1 or not check and not args:
        sys.exit(__doc__)
    bad = []
    if check:
        for path in sorted(OUT.glob("*.h")):
            head, _, rest = path.read_text(encoding="utf-8").partition(" line: ")
            want, _, rest = rest.partition("\n")
            if hashlib.sha256(rest.encode()).hexdigest() != want:
                bad.append(f"{path} was changed by hand")
    if args:
        directory = Path(args[0])
        found = sorted([*directory.glob("icudt*l.dat"), *directory.glob("data/in/icudt*l.dat")])
        if len(found) != 1:
            sys.exit(f"no data file of ICU in {directory}")
        uscript = next(p for p in (directory / "common/unicode/uscript.h", directory / "../../common/unicode/uscript.h") if p.exists())
        codes = re.findall(r"USCRIPT_\w+\s*=\s*(\d+),\s*/\*\s*(\w{4})\s*\*/", uscript.read_text(encoding="utf-8"))
        made, sizes, locales = files(Package(found[0]), {int(n): name for n, name in codes})
        for name, text in made.items():
            path = OUT / name
            if not check:
                OUT.mkdir(parents=True, exist_ok=True)
                path.write_text(text, encoding="utf-8")
            elif not path.exists() or unpacked(path.read_text(encoding="utf-8")) != unpacked(text):
                bad.append(f"{path} is not what {found[0]} gives")
        if not check:
            print(f"{len(locales.names)} locales, {len(locales.languages) - 1} languages")
            for name, (raw, packed) in sizes.items():
                print(f"{name:12} {raw:8} bytes, packed {packed:8}")
    if bad:
        sys.exit("\n".join(bad))


def unpacked(text):
    """A header with its blocks unpacked: versions of zlib pack the same in different ways"""
    def blocks(m):
        table = [tuple(map(int, x)) for x in re.findall(r"\{(\d+), (\d+), (\d+)\}", m[2])]
        data = b"".join(int(w, 16).to_bytes(8, "little") for w in re.findall(r"0x[0-9a-f]+", m[3]))
        parts = [(size, count, zlib.decompress(data[at:end], -15) if size else b"") for (at, size, count), (end, _, _) in zip(table, table[1:])]
        return f"{m[1]} {parts}"
    text = text.partition(" line: ")[2].partition("\n")[2]
    return re.sub(r"Block (k\w+)Blocks\[\] = \{([^;]*)\};\ninline constexpr uint64_t \w+\[\] = \{([^;]*)\};", blocks, text)


if __name__ == "__main__":
    main(sys.argv[1:])
