#!/usr/bin/env python3
# Makes lib/intl/data/ from the locale data of Unicode CLDR that ICU has in source/data/in/icudt*l.dat
# Copyright (C) 2027 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"""make-intl.py DIR            writes the files
make-intl.py --check [DIR]  fails if a file was changed by hand, or with DIR if it is not what DIR gives

DIR is icu/source of an unpacked ICU, or its directory data/in."""
import datetime
import functools
import hashlib
import re
import sys
import zlib
from pathlib import Path

sys.dont_write_bytecode = True
import icucoll
import lunar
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

    def reduce(self, fallback=lambda get, key, name: None):
        """Leaves out what the lookup finds without it; `fallback` says what the reader does if no parent has the key"""
        kept = {}
        for name in sorted(self.values, key=lambda n: len(self.locales.chain(n))):
            above = self.locales.chain(name)[1:]

            def seen(key, own=None):
                for n in ([own] if own else []) + above:
                    if key in kept.get(n, ()):
                        return kept[n][key]
                return fallback(lambda k: seen(k, name), key, name)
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

    def fallback(get, key, _):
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
    a.reduce(lambda get, key, _: codes[key - 1] if key else None)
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


# The fields in the order of ICU's UDateTimePatternField, with what CLDR calls them
FIELDS = [("Era", "era"), ("Year", "year"), ("Quarter", "quarter"), ("Month", "month"), ("Week", "week"), (None, "weekOfMonth"),
          ("Day-Of-Week", "weekday"), (None, "dayOfYear"), (None, "weekdayOfMonth"), ("Day", "day"), (None, "dayperiod"), ("Hour", "hour"),
          ("Minute", "minute"), ("Second", "second"), (None, None), ("Timezone", "zone")]
DAY_PERIODS = ["midnight", "noon", "morning1", "morning2", "afternoon1", "afternoon2", "evening1", "evening2", "night1", "night2"]
DATE_WIDTHS = ["wide", "abbreviated", "narrow"]


# The calendars, the ones after the first with what CLDR calls them. Those with ERAS count them by these numbers
CALENDARS = [("gregory", "gregorian"), ("generic", "generic"), ("buddhist", "buddhist"), ("coptic", "coptic"), ("ethioaa", "ethiopic-amete-alem"),
             ("ethiopic", "ethiopic"), ("hebrew", "hebrew"), ("indian", "indian"), ("islamic-civil", "islamic-civil"), ("islamic-tbla", "islamic-tbla"),
             ("islamic-umalqura", "islamic-umalqura"), ("iso8601", "iso8601"), ("japanese", "japanese"), ("persian", "persian"), ("roc", "roc"),
             ("chinese", "chinese"), ("dangi", "dangi")]
ERAS = {"gregorian": "01", "iso8601": "01", "roc": "01", "islamic-civil": "01", "islamic-tbla": "01", "islamic-umalqura": "01", "ethiopic": "01",
        "coptic": "01"}


def date_texts(locales, name, calendar):
    """What a calendar has in a locale: names and texts, and the patterns for skeletons and intervals"""
    of = lambda *path: locales.find("", name, "calendar", calendar, *path)
    table = lambda *path: locales.table("", name, "calendar", calendar, *path)
    joined = lambda v: None if v is None else "\2".join(v)
    numbered = lambda v: "\2".join(v) if isinstance(v, list) else v # with the numbering system of a pattern
    row = []
    patterns = of("DateTimePatterns")
    for i, pattern in enumerate(patterns[:8]):
        row.append(("Full Long Medium Short".split()[i % 4] + ("Date" if i > 3 else "Time"), numbered(pattern)))
    glue = of("DateTimePatterns%atTime") or patterns[9:13]
    row += [(f"Join{w}", glue[i]) for i, w in enumerate("Full Long Medium Short".split())]
    row.append(("JoinPlain", patterns[8]))
    row += [(f"Append{t.replace('-', '')}", of("appendItems", t)) for t, _ in FIELDS if t]
    row += [(f"Name{f[:1].upper() + f[1:]}", locales.find("", name, "fields", f, "dn")) for _, f in FIELDS if f]
    for what, title in (("monthNames", "Months"), ("dayNames", "Days")):
        for form, short in (("format", ""), ("stand-alone", "Alone")):
            row += [(f"{title}{short}{w.capitalize()}", joined(of(what, form, w))) for w in DATE_WIDTHS]
    for w, markers in zip(DATE_WIDTHS, ("AmPmMarkers", "AmPmMarkersAbbr", "AmPmMarkersNarrow")):
        row.append((f"AmPm{w.capitalize()}", joined(of(markers) or locales.find("", name, "calendar", "gregorian", markers))))
    for w in DATE_WIDTHS:
        own = lambda w: locales.table("", name, "calendar", "gregorian", "dayPeriod", "format", w)
        periods = {**own("abbreviated"), **own(w)}
        row.append((f"Periods{w.capitalize()}", joined([periods.get(p) or "" for p in DAY_PERIODS]) if periods else None))
    for w in DATE_WIDTHS:
        eras = table("eras", w)
        if calendar == "japanese": # before Meiji the years are those of the Gregorian calendar
            eras = {**locales.table("", name, "calendar", "gregorian", "eras", w), **eras}
        keys = ERAS.get(calendar) or sorted(eras, key=int)
        row.append((f"Eras{w.capitalize()}", joined([eras.get(k, "") for k in keys]) if calendar != "generic" else None))
    cyclic = calendar in ("chinese", "dangi") or None
    row.append(("YearNames", cyclic and joined(of("cyclicNameSets", "years", "format", "abbreviated"))))
    row += [(f"LeapMonth{w.capitalize()}", cyclic and of("monthPatterns", "format", w, "leap")) for w in DATE_WIDTHS]
    row.append(("LeapMonthNumeric", cyclic and of("monthPatterns", "numeric", "all", "leap")))
    row.append(("IntervalFallback", of("intervalFormats", "fallback")))
    return row, {k: numbered(v) for k, v in table("availableFormats").items()}, \
        {(k, f): numbered(v) for k, t in table("intervalFormats").items() if k != "fallback" for f, v in table("intervalFormats", k).items()}


def dates(locales):
    """What all calendars have, with the texts of the Gregorian one, and what others have of their own"""
    a = Area("dates", "Patterns and names of dates and times", locales)
    other = Area("calendars", "Patterns and names of the calendars that are not the Gregorian one", locales)
    # No option of ECMA-402 asks for quarters, weeks, or the ordinal of a day
    wanted = lambda skeleton: not re.search("[QwWD%-]|ddd", skeleton)
    every = {(n, c): date_texts(locales, n, c) for n in locales.names for _, c in CALENDARS}
    a.skeletons = sorted({k for _, formats, _ in every.values() for k in formats if wanted(k)})
    a.intervals = sorted({k for _, _, intervals in every.values() for k in intervals if wanted(k[0])})
    a.item_names = [n for n, _ in every["root", "gregorian"][0]]
    names = len(a.item_names)
    per = names + len(a.skeletons) + len(a.intervals)
    for name in locales.names:
        for c, (_, calendar) in enumerate(CALENDARS):
            row, formats, intervals = every[name, calendar]
            texts = [t for _, t in row] + [formats.get(k) for k in a.skeletons] + [intervals.get(k) for k in a.intervals]
            for i, text in enumerate(texts):
                if c == 0:
                    a.add(name, i, text)
                else: # "" says that there is none, and not that it is the one of another calendar
                    other.values.setdefault(name, {})[(c - 1) * per + i] = text if text is not None else ""
    a.constants = [("kOfSkeleton", names), ("kOfInterval", names + len(a.skeletons)), ("kItems", per)]
    a.reduce()

    def fallback(get, key, name):
        if key >= per:
            return get(key % per)
        found = next((a.values[n][key] for n in locales.chain(name) if key in a.values[n]), None)
        return found if found is not None else ""
    other.reduce(fallback)
    a.other = other
    minutes = lambda t: int(t[:2]) * 60 + int(t[3:])
    periods, by = locales.p.get("", "dayPeriods"), {}
    for language, rule in periods["locales"].items():
        text = []
        for period, when in periods["rules"][rule].items():
            if period in DAY_PERIODS:
                start = when.get("at") or when.get("from")
                end = when.get("before") or start
                text.append((minutes(start), minutes(end), DAY_PERIODS.index(period)))
        by.setdefault(";".join(f"{chr(ord('a') + p)}{s}-{e}" for s, e, p in sorted(text)), []).append(Locales.tag(language))
    a.periods = sorted((" ".join(sorted(v)), r) for r, v in by.items())
    return a


ZONE_FORMATS = ["regionFormat", "fallbackFormat", "gmtFormat", "hourFormat"]
ZONE_NAMES = ["ls", "ld", "lg", "ss", "sd", "sg"]
# Zones that the tz database has as links since 2024b (its file "backward"); ICU keeps them apart, and without names
ZONE_LINKS = {"EST5EDT": "America/New_York", "CST6CDT": "America/Chicago", "MST7MDT": "America/Denver", "PST8PDT": "America/Los_Angeles"}


def zones(locales):
    """Names of time zones: their cities, and those of the zones of the same time (metazones)"""
    a = Area("zones", "Names of time zones", locales)
    info, types, meta = (locales.p.get("", n) for n in ("zoneinfo64", "timezoneTypes", "metaZones"))
    known, old = types["typeMap"]["timezone"], types["typeAlias"]["timezone"]
    names, regions = info["Names"], dict(zip(info["Names"], info["Regions"]))

    def canonical(name):
        """ZoneMeta::getCanonicalCLDRID (i18n/zonemeta.cpp)"""
        name = ZONE_LINKS.get(name, name)
        for n in (name, *([names[info["Zones"][names.index(name)]]] if name in names and isinstance(info["Zones"][names.index(name)], int) else [])):
            key = n.replace("/", ":")
            if key in known or key in old:
                return n if key in known else old[key]
        return None
    a.names = sorted({c for n in [*names, *(k.replace(":", "/") for k in known)] for c in [canonical(n)] if c and c != "Etc/Unknown"})
    place = {n: i for i, n in enumerate(a.names)}
    a.others = sorted((n, place[c]) for n in {*names, *(k.replace(":", "/") for k in old)} for c in [canonical(n)] if c and n != c and c in place)
    metas = sorted({*meta["mapTimezones"], *(m[0] for t in meta["metazoneInfo"].values() for m in t)})
    single = {}
    for n in a.names:
        single.setdefault(regions.get(n, "001"), []).append(n)
    minutes = lambda t: (datetime.datetime.fromisoformat(t) - datetime.datetime(1970, 1, 1)) // datetime.timedelta(minutes=1)
    a.zones, a.periods = [], []
    for n in a.names:
        region = regions.get(n, "001")
        primary = region != "001" and (len(single[region]) == 1 or meta["primaryZones"].get(region) == n)
        a.zones.append(f"{{{quoted('' if region == '001' else region)}, {int(primary)}, {len(a.periods)}}}")
        for m, *when in meta["metazoneInfo"].get(n.replace("/", ":"), ()):
            a.periods.append((metas.index(m), minutes(when[0]) if when and not when[0].startswith("1970-01-01") else None,
                              minutes(when[1]) if when and not when[1].startswith("9999") else None))
    a.zones.append(f'{{"", 0, {len(a.periods)}}}')
    a.regions = [(m, "" if r == "001" else r, place[canonical(z)]) for m, t in enumerate(metas) for r, z in sorted(meta["mapTimezones"].get(t, {}).items())]
    cities, per = len(ZONE_FORMATS), len(ZONE_NAMES)
    of_meta = cities + len(a.names)
    of_zone = of_meta + per * len(metas)
    a.constants = [("kOfCity", cities), ("kOfMetas", of_meta), ("kOfZone", of_zone), ("kForms", per), ("kMetaGmt", metas.index("GMT"))]
    for name in locales.names:
        strings = locales.table("zone/", name, "zoneStrings")
        for i, k in enumerate(ZONE_FORMATS):
            a.add(name, i, strings.get(k))
        for first, step, keys in ((of_meta, "meta:", metas), (of_zone, "", a.names)):
            for i, key in enumerate(keys):
                key = step + key.replace("/", ":")
                if key in strings:
                    texts = locales.table("zone/", name, "zoneStrings", key)
                    if not step:
                        a.add(name, cities + i, texts.get("ec"))
                    for t, field in enumerate(ZONE_NAMES):
                        if field in texts:
                            a.add(name, first + per * i + t, texts[field].replace("\u2205\u2205\u2205", "")) # says that there is none
    a.reduce()
    return a


def regions(locales):
    a = Area("regions", "Names of regions", locales)
    a.codes = sorted({c for n in locales.names for c in (locales.own("region/", n, ("Countries",)) or ())})
    for name in locales.names:
        for t, tree in enumerate(("Countries", "Countries%short")):
            for c, text in locales.table("region/", name, tree).items():
                if c in a.codes:
                    a.add(name, 2 * a.codes.index(c) + t, text)
    a.reduce(lambda get, key, _: get(key - 1) if key % 2 else a.codes[key // 2])
    return a


RELATIVE_UNITS = ["year", "quarter", "month", "week", "day", "hour", "minute", "second"]
LIST_TYPES = ["standard", "or", "unit"]
# What ECMA-402 calls the fields of a date, with the names of CLDR
NAMED_FIELDS = [("era", "era"), ("year", "year"), ("quarter", "quarter"), ("month", "month"), ("weekOfYear", "week"), ("weekday", "weekday"),
                ("day", "day"), ("dayPeriod", "dayperiod"), ("hour", "hour"), ("minute", "minute"), ("second", "second"), ("timeZoneName", "zone")]
SHORTER = ["", "-short", "-narrow"]


def phrases(locales):
    a = Area("phrases", "Lists, times relative to now, and names of the fields of a date", locales)
    for name in locales.names:
        row = [locales.find("", name, "listPattern", t + w, which) for t in LIST_TYPES for w in SHORTER for which in ("2", "start", "middle", "end")]
        a.relative = len(row)
        for unit in RELATIVE_UNITS:
            for w in SHORTER:
                words = locales.table("", name, "fields", unit + w, "relative")
                row.append("\2".join(words.get(str(n)) or "" for n in range(-2, 3)))
                row += [locales.forms("", name, "fields", unit + w, "relativeTime", which) for which in ("past", "future")]
        a.fields = len(row)
        row += [locales.find("", name, "fields", f + w, "dn") for _, f in NAMED_FIELDS for w in SHORTER]
        a.clock = len(row)
        system = locales.find("", name, "NumberElements", "default")
        row.append(locales.find("", name, "NumberElements", system, "symbols", "timeSeparator") or
                   locales.find("", name, "NumberElements", "latn", "symbols", "timeSeparator"))
        for key, text in enumerate(row):
            a.add(name, key, text)
    a.reduce()
    return a


def languages(locales):
    """Names by code; the letter before the code is L for a language, s for its short name, S for a script, t for its short name, A if it stands
    alone, V for a variant, C for a calendar, P for the patterns that join them"""
    a = Area("languages", "Names of languages, scripts and calendars", locales)
    calendars = {old: new for new, old in CALENDARS}
    tables = {"L": ("Languages",), "s": ("Languages%short",), "S": ("Scripts",), "t": ("Scripts%short",), "A": ("Scripts%stand-alone",), "V": ("Variants",),
              "C": ("Types", "calendar"), "P": ("localeDisplayPattern",)}
    found = {}
    for name in locales.names:
        for letter, path in tables.items():
            for code, text in locales.table("lang/", name, *path).items():
                if isinstance(text, str):
                    found.setdefault(name, {})[letter + (calendars.get(code, code) if letter == "C" else code).replace("_", "-")] = text
    a.codes = sorted({c for of in found.values() for c in of}, key=lambda c: c.encode())
    place = {c: i for i, c in enumerate(a.codes)}
    for name, of in found.items():
        for code, text in of.items():
            a.add(name, place[code], text)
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
    short = {name.replace(":", "/"): value for name, value in zones["typeMap"]["timezone"].items()}
    for old, new in {**{n: n for n in short}, **zones["typeAlias"]["timezone"]}.items(): # those that are written like a value
        if re.fullmatch("[A-Za-z0-9]{3,8}", old) and new in short and short[new] != old.lower():
            rules[f"utz-{old.lower()}"] = short[new]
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


def collations(package, locales):
    """Two headers: the orders of the languages, and those that have all ideographs"""
    o = icucoll.Orders(package)
    rows_, defaults, orders, blocks = o.tables(locales)
    made = []
    for name, about, list_ in (("collations", "How texts are sorted", blocks[0]), ("ideographs", "How Chinese, Japanese and Korean sort ideographs", blocks[1])):
        a = Area(name, about, locales)
        a.blocks = lambda list_=list_: [(None, 1, b) for b in list_]
        made.append((a, area_text(a)))
    first, rest, pool = o.latin()
    common = o.whole(icucoll.COMMON)
    body = "// The names of the types, as in -u-co-\n" + texts("kCollationTypes", o.TYPES.values())
    body += "struct Collation {\n    uint16_t locale;\n    uint8_t  type, order;\n};\n"
    body += f"inline constexpr Collation kCollations[] = {{\n{rows(f'{{{a}, {b}, {c}}}' for a, b, c in rows_)}\n}};\n"
    body += "// The type of those that do not take the standard one of their parents\nstruct DefaultCollation {\n    uint16_t locale;\n    uint8_t  type;\n};\n"
    body += f"inline constexpr DefaultCollation kDefaultCollations[] = {{\n{rows(f'{{{a}, {b}}}' for a, b in defaults)}\n}};\n"
    body += "enum : uint8_t { kIdeographs = 1, kSearch = 2, kIgnoresPunctuation = 4, kUpperFirst = 8, kAccentsBackward = 16 };\n"
    body += "struct OrderOfTexts {\n    uint8_t block, flags; // kIdeographs: in that area; kSearch: with what the root has for searches\n};\n"
    body += f"inline constexpr OrderOfTexts kOrders[] = {{\n{rows(f'{{{b}, ' + (' | '.join(f) or '0') + '}' for b, f in orders)}\n}};\n"
    search = next(i for l, t, i in rows_ if l == locales.number["root"] and list(o.TYPES)[t] == "search")
    body += f"inline constexpr uint8_t kOrderOfSearch = {search}, kStandardType = {list(o.TYPES).index('standard')}, kSearchType = {list(o.TYPES).index('search')};\n\n"
    body += "// Weights of the root, see lib/intl/collation.h: how many places there are, those of numbers and the last punctuation, and the accent and\n"
    body += f"// the third level of most characters\ninline constexpr uint32_t kPlaces = {o.root.ranks.count}, kPlaceOfNumbers = {o.number}, kLastPunctuation = {o.punctuation}, "
    body += f"kCommon = 0x{common & 0x7fffffff:x};\n"
    body += f"// The characters with the value 0 of all decimal digits\ninline constexpr uint32_t kZeros[] = {{\n{rows(hex(z) for z in o.zeros)}\n}};\n"
    body += "// For U+0000 to U+017F and U+0300 to U+036F the first weight; then eight times the place of the others, and their number, or 7: look in the block\n"
    body += f"inline constexpr uint64_t kLatin[] = {{\n{rows(hex(w) for w in first)}\n}};\ninline constexpr uint16_t kLatinRest[] = {{\n{rows(map(str, rest))}\n}};\n"
    body += f"inline constexpr uint64_t kLatinMore[] = {{\n{rows(hex(w) for w in pool)}\n}};\n\n"
    return body, made


def keys_text(area, prefix):
    return "".join(f"inline constexpr uint16_t {name.replace('k', 'k' + prefix, 1)} = {value};\n" for name, value in area.constants)


def tables_of_calendars(source):
    """What ICU has in its code"""
    years = re.search(r"nonLeapYears\[\] = \{([^}]*)\}", (source / "persncal.cpp").read_text(encoding="utf-8"))[1]
    months = re.search(r"UMALQURA_MONTHLENGTH\[\] = \{(.*?)\n\};", (source / "islamcal.cpp").read_text(encoding="utf-8"), re.S)[1]
    months = re.findall(r"0x[0-9A-F]{4}", re.sub(r"//.*", "", months))
    return ("\n// Years of the Persian calendar that have no leap day though the rule of 33 years gives them one, which the next year has\n"
            f"inline constexpr uint16_t kPersianCommon[] = {{\n{rows(re.findall('[0-9]+', years))}\n}};\n"
            "\n// Umm al-Qura from 1300 on: the months of 30 days in each year, the first one in the bit 11\n"
            f"inline constexpr uint16_t kUmalqura[] = {{\n{rows(months)}\n}};\n\n" + lunar_tables())


def lunar_tables():
    """Years that begin with a new moon; the one day that the calendar of China differs from is where that is near midnight"""
    def packed(zone):
        for year, (start, sizes, leap) in zip(range(1900, 2101), lunar.years(1900, 2100, zone)):
            first = start - (datetime.date(year, 1, 1) - datetime.date(1970, 1, 1)).days
            yield hex(first << 17 | leap << 13 | sum((size == 30) << i for i, size in enumerate(sizes)))
    body = "// The Chinese and the Korean calendar from 1900 on (scripts/lunar.py): the months of 30 days in each year, the first one in the bit 0;\n"
    body += "// from bit 13 the place of the leap month, or 0; from bit 17 the first day after January 1\ninline constexpr uint32_t kLunar[2][201] = {\n"
    return body + "".join(f"    {{\n{rows(packed(zone), indent='        ')}\n    }},\n" for zone in (lunar.chinese, lunar.korean)) + "};\n\n"


def directions_of_scripts(source):
    """The scripts that are written from left to right, and the others"""
    # CLDR's metadata of scripts leaves the direction of these open
    known = re.findall(r"^    0x\w+ \| ([\w |]+),  // (\w{4})$", (source / "uscript_props.cpp").read_text(encoding="utf-8"), re.M)
    return [sorted(s for flags, s in known if ("RTL" in flags) == rtl and s not in ("Brai", "Zyyy", "Zinh", "Zzzz")) for rtl in (False, True)]


def places(locales, directions):
    data = locales.p.get("", "supplementalData")
    named = {c: chr(ord("a") + i) for i, (_, c) in enumerate(CALENDARS)}
    several = lambda v: [v] if isinstance(v, str) else v
    body = "// Each is a region, or a language in a region, and behind = what is usual there, in the order of use\n// The letters of the hours\n"
    body += texts("kHoursOfPlace", [f"{Locales.tag(k)}=" + "".join(dict.fromkeys(h[0] for h in [t["preferred"], *several(t["allowed"])])) for k, t in sorted(data["timeData"].items())])
    body += "// The first day of a week, 1 for Monday to 7, and those of the weekend\n"
    day = lambda n: (n + 5) % 7 + 1 # ICU has 1 for Sunday
    weeks = []
    for region, (first, _, begin, _, end, _) in sorted(data["weekData"].items()):
        weekend = sorted(day(begin + i) for i in range((end - begin) % 7 + 1))
        weeks.append(f"{region}={day(first)}" + "".join(map(str, weekend)))
    body += texts("kWeekOfPlace", weeks)
    body += "// The calendars that there are, a for the first one of kCalendars\n"
    body += texts("kCalendarsOfPlace", [f"{r}=" + "".join(named[c] for c in v if c in named) for r, v in sorted(data["calendarPreferenceData"].items())])
    for name, about, list_ in zip(("kLeftToRight", "kRightToLeft"), ("Scripts from left to right", "and from right to left"), directions):
        joined = "".join(list_)
        body += f"// {about}\ninline constexpr char {name}[] =\n" + "\n".join("    " + quoted(joined[i:i + 120]) for i in range(0, len(joined), 120)) + ";\n"
    return body


def files(package, scripts, calendar_tables, directions):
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
    d = dates(locales)
    body = keys_text(d, "Date")
    body += "enum class DateItem : uint8_t {\n" + rows(d.item_names) + "\n};\n\n"
    body += "// The skeletons that have a pattern; for an interval with the largest field that differs behind a /\n"
    body += texts("kSkeletons", d.skeletons) + texts("kIntervals", [f"{k}/{f}" for k, f in d.intervals])
    body += "\n// When the parts of a day begin and end, in minutes: a to j for midnight, noon, and two each for morning, afternoon, evening, night\n"
    body += "inline constexpr struct {\n    const char* languages;\n    const char* rules;\n} kDayPeriods[] = {\n"
    body += "".join(f"    {{{quoted(x)}, {quoted(y)}}},\n" for x, y in d.periods) + "};\n\n" + area_text(d)
    put("dates", d.about, body, block)
    o = d.other
    body = "// The calendars; the second one is for what the ones after it share\n" + texts("kCalendars", [n for n, _ in CALENDARS])
    body += calendar_tables + area_text(o)
    put("calendars", o.about, body, block)
    sizes.update(dates=d.size, calendars=o.size)
    put("places", "What is usual in the regions, and the direction of scripts", places(locales, directions))
    r = regions(locales)
    put("regions", r.about, "// The codes of the regions; each has a name and a short one\n" + texts("kRegions", r.codes) + "\n" + area_text(r), block)
    z = zones(locales)
    body = keys_text(z, "Zone")
    body += "enum class ZoneItem : uint8_t { " + ", ".join(f[:1].upper() + f[1:] for f in ZONE_FORMATS) + " };\n\n"
    body += "// The names of CLDR for the zones, and after them all others with the number of the zone\n" + texts("kZoneNames", z.names)
    body += texts("kOtherZoneNames", [n for n, _ in z.others]) + f"inline constexpr uint16_t kZoneOfOther[] = {{\n{rows(str(i) for _, i in z.others)}\n}};\n\n"
    body += "struct Zone {\n    char     region[3];\n    bool     primary; // named after its region\n    uint16_t periods; // up to those of the next zone\n};\n"
    body += f"inline constexpr Zone kZones[] = {{\n{rows(z.zones)}\n}};\n\n"
    body += "// When a zone has the time of a metazone, in minutes since 1970\n"
    body += "struct ZonePeriod {\n    uint8_t meta;\n    int32_t from, to;\n};\n"
    body += f"inline constexpr ZonePeriod kZonePeriods[] = {{\n" + rows(f"{{{m}, {'INT32_MIN' if a is None else a}, {'INT32_MAX' if b is None else b}}}" for m, a, b in z.periods) + "\n};\n\n"
    body += "// The zone that stands for a metazone in a region, and in the world\n"
    body += "struct ZoneOfMeta {\n    uint8_t  meta;\n    char     region[3];\n    uint16_t zone;\n};\n"
    body += f"inline constexpr ZoneOfMeta kZoneOfMeta[] = {{\n" + rows(f"{{{m}, {quoted(r)}, {n}}}" for m, r, n in z.regions) + "\n};\n\n" + area_text(z)
    put("zones", z.about, body, block)
    sizes.update(regions=r.size, zones=z.size)
    f = phrases(locales)
    body = "// Lists: for each type (and, or, unit) and width (long, short, narrow) the patterns for two, the start, the middle and the end.\n"
    body += "// Times: for each unit and width the words for -2 to 2, the pattern for the past and the one for the future.\n// Clock: what stands between hours and minutes\n"
    body += f"inline constexpr uint16_t kPhraseOfTime = {f.relative}, kPhraseOfField = {f.fields}, kPhraseOfClock = {f.clock};\n"
    body += texts("kRelativeUnits", RELATIVE_UNITS) + "// The fields of a date, each with a name for each width\n" + texts("kDateFields", [n for n, _ in NAMED_FIELDS])
    put("phrases", f.about, body + "\n" + area_text(f), block)
    g = languages(locales)
    body = "// The codes of all names. Before each is a letter: L for a language, s for its short name, S for a script, t for its short name,\n"
    body += "// A if it stands alone, V for a variant, C for a calendar, P for the patterns that join them\n"
    put("languages", g.about, body + texts("kNamedCodes", g.codes) + "\n" + area_text(g), block)
    sizes.update(phrases=f.size, languages=g.size)
    body, orders = collations(package, locales)
    for a, text in orders:
        put(a.name, a.about, (body if a.name == "collations" else "") + text, block)
        sizes[a.name] = a.size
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
        made, sizes, locales = files(Package(found[0]), {int(n): name for n, name in codes}, tables_of_calendars(uscript.parents[2] / "i18n"),
                                     directions_of_scripts(uscript.parents[1]))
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
