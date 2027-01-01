# SPDX-License-Identifier: GPL-2.0-only
# Copyright (C) 2027 René Rebe <rene@exactco.de>
"""Reads the sorting data of ICU: for each character, and each sequence that sorts as one, its weights"""
import bisect
import struct
import unicodedata

FALLBACK, UNASSIGNED, NO_CE32 = 0xC0, 0xFFFFFFFF, 1
COMMON = 0x05000500


class Trie2:
    """Code points to values (ICU's utrie2.h), the serialized form with 32 bits"""

    def __init__(self, data):
        sig, options, index, shifted, _, _, high = struct.unpack_from("<I6H", data, 0)
        assert sig == 0x54726932 and options & 15 == 1
        self.index = struct.unpack_from(f"<{index}H", data, 16)
        self.data = struct.unpack_from(f"<{shifted * 4}I", data, 16 + index * 2)
        self.high = high << 11

    def get(self, c):
        return self.data[self.block(c) + (c & 31)] if c < self.high else self.data[-4]

    def used(self):
        """All characters but those in blocks whose values are all FALLBACK"""
        for start in range(0, 0x110000, 32):
            block = self.block(start)
            if start >= self.high or any(v != FALLBACK for v in self.data[block:block + 32]):
                if start < self.high or self.data[-4] != FALLBACK:
                    yield from range(start, start + 32)

    def block(self, c):
        if c < 0x10000:
            return self.index[(0x800 - (0xD800 >> 5) if 0xD800 <= c < 0xDC00 else 0) + (c >> 5)] << 2
        return self.index[self.index[0x840 - 32 + (c >> 11)] + (c >> 5 & 63)] << 2 if c < self.high else 0


def strings(units, at):
    """All strings of a trie (ICU's ucharstrie.h) with their values"""
    out = []

    def value(pos, lead):
        if lead < 0x4000:
            return lead, pos
        if lead < 0x7FFF:
            return (lead - 0x4000) << 16 | units[pos], pos + 1
        return units[pos] << 16 | units[pos + 1], pos + 2

    def branch(pos, n, text):
        while n > 5:
            delta, after = units[pos + 1], pos + 2
            if delta >= 0xFC00:
                if delta == 0xFFFF:
                    delta, after = units[after] << 16 | units[after + 1], after + 2
                else:
                    delta, after = (delta - 0xFC00) << 16 | units[after], after + 1
            branch(after + delta, n >> 1, text)
            pos, n = after, n - (n >> 1)
        for _ in range(n - 1):
            unit, lead = units[pos], units[pos + 1]
            v, pos = value(pos + 2, lead & 0x7FFF)
            if lead & 0x8000:
                out.append((text + (unit,), v))
            else:
                walk(pos + v, text + (unit,))
        walk(pos + 1, text + (units[pos],))

    def walk(pos, text):
        node, pos = units[pos], pos + 1
        if node & 0x8000:
            out.append((text, value(pos, node & 0x7FFF)[0]))
            return
        if node >= 0x40:
            if node < 0x4040:
                v = (node >> 6) - 1
            elif node < 0x7FC0:
                v, pos = ((node & 0x7FC0) - 0x4040) << 10 | units[pos], pos + 1
            else:
                v, pos = units[pos] << 16 | units[pos + 1], pos + 2
            out.append((text, v))
            node &= 0x3F
        if node < 0x30:
            if node == 0:
                node, pos = units[pos], pos + 1
            branch(pos, node + 1, text)
        else:
            n = node - 0x2F
            walk(pos + n, text + tuple(units[pos:pos + n]))
    walk(at, ())
    return [(struct.pack(f"<{len(t)}H", *t).decode("utf-16-le"), v) for t, v in out]


class Collation:
    """One order of ICU; `base` is the one of the root if this is of a locale. A weight is as in ICU: 32 bits for the primary one, 16 each
    for the secondary and the tertiary one, which has the case in its highest two bits"""

    def __init__(self, data, base=None):
        self.base = base
        data = data[struct.unpack_from("<H", data, 0)[0]:]
        n = struct.unpack_from("<i", data, 0)[0]
        ix = struct.unpack_from(f"<{n}i", data, 0)
        part = lambda i, size, code: struct.unpack_from(f"<{(ix[i + 1] - ix[i]) // size}{code}", data, ix[i]) if i + 1 < n else ()
        self.options, self.numeric = ix[1] & 0xFFFF, ix[1] >> 24 & 0xFF
        codes = [c & 0xFFFFFFFF for c in part(5, 4, "i")]
        self.reorder = [c for c in codes if c < 0x10000] # scripts, and the limits of ranges with the move of their highest byte
        self.ranges = [c for c in codes if c >= 0x10000]
        self.table = part(6, 1, "B")
        self.trie = Trie2(data[ix[7]:ix[8]]) if n > 8 and ix[8] - ix[7] >= 8 else None
        self.ces, self.ce32s, self.contexts = part(9, 8, "Q"), part(11, 4, "I"), part(13, 2, "H")
        self.scripts = part(16, 2, "H")

    def moved(self, primary):
        """The weight with the order of the scripts in this locale"""
        if not self.reorder or primary <= 0x1FFFFFF:
            return primary
        high = self.table[primary >> 24]
        if high:
            return high << 24 | primary & 0xFFFFFF
        for r in self.ranges:
            if primary | 0xFFFF < r:
                return primary + (r << 24) & 0xFFFFFFFF
        return primary

    def last_of_group(self, group):
        """The highest weight of the spaces (0), punctuation (1), symbols (2), currencies (3)"""
        n = self.scripts[0]
        index, starts = self.scripts[1:n + 17], self.scripts[n + 17:]
        return (starts[index[n + group] + 1] << 16) - 1

    def simple(self, ce32, c):
        """The weights of an entry without context, or None for those of the base"""
        if ce32 & 0xFF < 0xC0:
            return [(ce32 & 0xFFFF0000) << 32 | (ce32 & 0xFF00) << 16 | (ce32 & 0xFF) << 8]
        tag, index, length = ce32 & 15, ce32 >> 13, ce32 >> 8 & 31
        if ce32 == UNASSIGNED:
            return [implicit(c) << 32 | COMMON]
        if tag == 0:
            return None
        if tag == 1:
            return [(ce32 & 0xFFFFFF00) << 32 | COMMON]
        if tag == 2:
            return [ce32 & 0xFFFFFF00]
        if tag == 4:
            return [(ce32 & 0xFF000000) << 32 | 0x05000000 | (ce32 & 0xFF0000) >> 8, (ce32 & 0xFF00) << 16 | 0x0500]
        if tag == 5:
            return [w for i in range(length) for w in self.simple(self.ce32s[index + i], c)]
        if tag == 6:
            return list(self.ces[index:index + length])
        if tag == 14:
            ce = self.ces[index]
            return [offset(ce >> 32, bool(ce & 0x80), (c - (ce >> 8 & 0xFFFFFF)) * (ce & 0x7F)) << 32 | COMMON]
        raise ValueError(f"{c:x}: {ce32:x}")

    def entries(self, c):
        """(text before, text after, weights) for a character and for what sorts as one with it; nothing if all is as in the base"""
        ce32 = self.trie.get(c)
        if ce32 == FALLBACK:
            return []
        while ce32 & 0xFF >= 0xC0 and ce32 & 15 in (10, 11): # a digit, and U+0000
            ce32 = self.ce32s[ce32 >> 13 if ce32 & 15 == 10 else 0]
        out = []

        def after(ce32, before):
            if ce32 & 0xFF >= 0xC0 and ce32 & 15 == 9 and ce32 != UNASSIGNED:
                at = ce32 >> 13
                rest = [("", self.contexts[at] << 16 | self.contexts[at + 1])] + strings(self.contexts, at + 2)
            else:
                rest = [("", ce32)]
            for text, one in rest:
                if one & 0xFF >= 0xC0 and one & 15 == 9 and one != UNASSIGNED:
                    raise ValueError("contraction in a contraction")
                out.append((before, text, self.simple(one, c) if one != NO_CE32 else "none"))
        if ce32 & 0xFF >= 0xC0 and ce32 & 15 == 8 and ce32 != UNASSIGNED:
            at = ce32 >> 13
            after(self.contexts[at] << 16 | self.contexts[at + 1], "")
            for text, one in strings(self.contexts, at + 2):
                after(one, text[::-1])
        elif ce32 & 0xFF >= 0xC0 and ce32 & 15 == 12:
            return [] # a syllable of Hangul: those of its parts
        else:
            after(ce32, "")
        return out


def implicit(c):
    c += 1
    return 0xFE000000 | (4 + c // 18 // 254 % 251) << 16 | (2 + c // 18 % 254) << 8 | (2 + c % 18 * 14)


def offset(primary, compressible, n):
    n += (primary >> 8 & 0xFF) - 2
    out, n = (n % 254 + 2) << 8, n // 254
    low, size = (4, 251) if compressible else (2, 254)
    n += (primary >> 16 & 0xFF) - low
    return out | (n % size + low) << 16 | (primary & 0xFF000000) + (n // size << 24)


def number(n):
    """7 bits in each byte, the low ones first; all but the last with the high bit"""
    out = bytearray()
    while n > 0x7f:
        out.append(n & 0x7f | 0x80)
        n >>= 7
    out.append(n)
    return bytes(out)


def signed(n):
    return number(n * 2 if n >= 0 else -n * 2 - 1)


INDEX = "\ufdd0\ufdd1" # what begins with these is for the letters of an index
LAST = 0xFF000000 # U+FFFD and U+FFFF: behind the characters without an entry, whose places are made of their number
UNKNOWN = 0x110000 >> 15
SUB, SUB2, SUB3 = 15, 9, 6 # bits for the weights that a locale puts behind one of the root; those have 18, 9 and 5


class Order:
    """One order of a locale: for each character all its entries, in the weights of ICU"""

    def __init__(self, name, kind, data, base):
        self.name, self.kind, self.parent = name, kind, None
        self.c = Collation(data, base.c if base else None) if data else base.c
        self.options = self.c.options
        self.own = {}
        if self.c.trie and (data or not base):
            for c in self.c.trie.used():
                if 0xD800 <= c < 0xE000 or 0xAC00 <= c < 0xD7A4 or chr(c) in INDEX:
                    continue
                entries = []
                for before, after, ces in self.c.entries(c):
                    if ces != "none" and (ces is not None or base):
                        entries.append((before, after, tuple(w & 0xFFFFFFFFFFFFFF3F for w in (base.plain(c) if ces is None else ces))))
                if entries and (base or entries[0][2] != (implicit(c) << 32 | COMMON,)):
                    self.own[c] = tuple(entries)
        if base:
            self.own = {c: e for c, e in self.own.items() if base.entries(c) != e}
        self.base = base

    def entries(self, c):
        if c in self.own:
            return self.own[c]
        return self.base.entries(c) if self.base else ((("", "", (implicit(c) << 32 | COMMON,))),)

    def plain(self, c):
        return next(w for b, a, w in self.entries(c) if not b and not a)

    def weights(self, text):
        """Those of a text in NFD (UTS #10, step 2)"""
        out, text, i = [], list(text), 0
        while i < len(text):
            c, before = text[i], "".join(text[:i])
            fits = [(b, a, w) for b, a, w in self.entries(ord(c)) if before.endswith(b) and "".join(text[i + 1:]).startswith(a)]
            b, a, w = max(fits, key=lambda e: (len(e[0]), len(e[1])))
            i += 1 + len(a)
            last, at = 0, i
            while at < len(text) and (k := unicodedata.combining(text[at])):
                longer = [e for e in self.entries(ord(c)) if e[0] == b and e[1] == a + text[at]]
                if longer and last < k:
                    (b, a, w), _ = longer[0], text.pop(at)
                else:
                    last, at = k, at + 1
            out += w
        return tuple(out)

    def reduce(self):
        """Without what NFD takes apart if its parts give the same; returns what would differ"""
        nfd, bad = lambda s: unicodedata.normalize("NFD", s), []
        for c, entries in list(self.own.items()):
            kept = []
            for b, a, w in entries:
                text = chr(c) + a
                if nfd(text) == text:
                    kept.append((b, a, w))
                elif not b and self.weights(nfd(text)) != w:
                    bad.append(text)
            if kept:
                self.own[c] = tuple(sorted(kept, key=lambda e: (-len(e[0]), -len(e[1]), e[0], e[1])))
            else:
                del self.own[c]
        return bad


class Ranks:
    """The weights as places in the sorted ones of the root, and behind each place those that locales put there"""

    def __init__(self, root, orders):
        every = [w for o in orders for e in o.own.values() for _, _, ces in e for w in ces]
        parts = (lambda w: w >> 32, lambda w: w >> 16 & 0xFFFF, lambda w: w & 0x3F3F)
        roots = [w for e in root.own.values() for _, _, ces in e for w in ces]
        self.moved = orders[0].c.moved
        self.places = []
        for i, part in enumerate(parts):
            known = {part(w) for w in roots if w >> 56 != 0xFE}
            new = {part(w) for w in every if w >> 56 != 0xFE}
            if i == 0:
                known, new = {self.moved(w) for w in known}, {self.moved(w) for w in new}
            known, new, table, n, sub = sorted(known), sorted(new - known), {}, 0, {}
            for place, w in enumerate(known):
                table[w] = (place + (UNKNOWN if i == 0 and w >= LAST else 0), 0)
            for w in new:
                at = bisect.bisect_left(known, w) - 1
                sub[at] = sub.get(at, 0) + 1
                table[w] = (at, sub[at])
            assert max(sub.values(), default=0) < 1 << (SUB, SUB2, SUB3)[i] and len(known) < 1 << (18, 9, 5)[i]
            self.places.append((known, table))
        self.count = bisect.bisect_left(self.places[0][0], LAST)

    def of(self, w):
        """(rank, rank behind it, second weight, third one)"""
        assert w >> 56 != 0xFE
        rank, sub = self.places[0][1][self.moved(w >> 32)]
        second, sub2 = self.places[1][1][w >> 16 & 0xFFFF]
        third, sub3 = self.places[2][1][w & 0x3F3F]
        return rank, sub, second << SUB2 | sub2, (w >> 14 & 3) << 11 | third << SUB3 | sub3


def packed(order, ranks, moves):
    """An order as columns of numbers, see lib/intl/collation.h"""
    runs, contexts, last = [], [], None
    for c in sorted(order.own):
        entries = order.own[c]
        if len(entries) == 1 and len(entries[0][2]) == 1:
            rank, sub, second, third = ranks.of(entries[0][2][0])
            if last and c == last[0] + last[1] and [second, third] == last[5:]:
                step = next((m for m, (x, y) in enumerate(((0, 0), (1, 0), (0, 1))) if (rank - last[3], sub - last[4]) == (x * last[1], y * last[1])), None)
                if step is not None and (last[1] == 1 or step == last[2]):
                    last[1], last[2] = last[1] + 1, step
                    continue
            last = [c, 1, 0, rank, sub, second, third]
        else:
            last = [c, 1, 3, len(entries), 0, 0, 0]
            contexts += entries
        runs.append(last)
        if last[2] == 3:
            last = None
    columns = [bytearray() for _ in range(7)]
    for old, new in moves:
        columns[0] += number(old) + number(new)
    at = rank = sub = 0
    for c, n, step, r, s, second, third in runs:
        columns[1] += number(c - at)
        columns[2] += number(n << 2 | step)
        at = c + n
        if step == 3:
            columns[3] += number(r)
            continue
        columns[3] += signed(r - rank)
        columns[4] += signed(s - sub)
        columns[5] += number(second)
        columns[6] += number(third)
        rank, sub = r + (n - 1) * (step == 1), s + (n - 1) * (step == 2)
    for before, after, ces in contexts:
        columns[1] += number(len(before)) + number(len(after)) + number(len(ces)) + b"".join(number(ord(c)) for c in before + after)
        for w in ces:
            r, s, second, third = ranks.of(w)
            columns[3] += signed(r - rank)
            columns[4] += signed(s - sub)
            columns[5] += number(second)
            columns[6] += number(third)
            rank, sub = r, s
    head = b"".join(number(n) for n in (len(moves), len(runs), len(contexts), sum(len(e[2]) for e in contexts), sum(len(e[0] + e[1]) for e in contexts),
                                        *map(len, columns)))
    return head + b"".join(columns)


class Orders:
    def __init__(self, package):
        self.root = Order("root", "standard", package.bytes("coll/ucadata.icu"), None)
        self.list, self.bad, self.defaults, self.parents = [self.root], {}, {}, {}
        for name in sorted(package.names("coll/")):
            bundle = package.get("coll/", name)
            tables = bundle.get("collations")
            self.parents[name] = bundle.get("%%Parent") or (name.rsplit("_", 1)[0] if "_" in name else "root")
            if not isinstance(tables, dict):
                continue
            if "default" in tables:
                self.defaults[name] = tables["default"]
            for kind, table in sorted(tables.items()):
                if isinstance(table, dict) and table.get("%%CollationBin") and (name, kind) != ("root", "standard"):
                    self.list.append(Order(name, kind, bytes(table["%%CollationBin"]), self.root))
        search = next(o for o in self.list if (o.name, o.kind) == ("root", "search"))
        for o in self.list:
            bad = o.reduce()
            if bad:
                self.bad[o.name, o.kind] = bad
        for o in self.list:
            if o.kind == "search" and o is not search:
                o.parent, mine = search, o.own
                effective = lambda c: mine.get(c) or self.root.own.get(c)
                o.own = {c: e for c in sorted({*mine, *search.own}) if (e := effective(c)) and e != search.own.get(c)}
        shared = Ranks(self.root, [o for o in self.list if o.kind == "search"])
        self.blocks = []
        for o in self.list:
            o.ranks = shared if o.kind == "search" else Ranks(self.root, [o])
            o.moves = self.moves(o.c, o.ranks)
            o.block = packed(o, o.ranks, o.moves)
        first = self.root.ranks.places[0][0]
        # Numbers stand where ICU has a lead byte for them
        self.number = bisect.bisect_left(first, self.root.c.numeric << 24) - 1
        self.punctuation = bisect.bisect_right(first, self.root.c.last_of_group(1)) - 1
        self.zeros = [c for c in range(0x110000) if (w := self.root.c.trie.get(c)) & 0xFF >= 0xC0 and w & 15 == 10 and w >> 8 & 31 == 0]

    def moves(self, c, ranks):
        """(how many ranks of the root, the new rank of the first one) for the parts that other scripts are put between"""
        out = []
        for w in self.root_weights():
            new = ranks.places[0][1][c.moved(w)][0]
            if out and new == out[-1][1] + out[-1][0]:
                out[-1][0] += 1
            else:
                out.append([1, new])
        return out if len(out) > 1 else []

    def root_weights(self):
        if not hasattr(self, "_weights"):
            self._weights = sorted({w >> 32 for e in self.root.own.values() for _, _, ces in e for w in ces if w >> 32 < LAST})
        return self._weights

    TYPES = {"compat": "compat", "dictionary": "dict", "emoji": "emoji", "eor": "eor", "phonebook": "phonebk", "phonetic": "phonetic", "pinyin": "pinyin",
             "search": "search", "searchjl": "searchjl", "standard": "standard", "stroke": "stroke", "traditional": "trad", "unihan": "unihan",
             "zhuyin": "zhuyin"}
    LATIN = [*range(0x180), *range(0x300, 0x370)]

    def latin(self):
        """For the characters of Latin languages and the marks the first weight, and for the others their number and where they are"""
        first, rest, pool, where = [], [], [], {}
        for c in self.LATIN:
            text = unicodedata.normalize("NFD", chr(c))
            ces = [self.whole(w) for w in self.root.weights(text)]
            slow = len(ces) > 7 or any(b or a and not unicodedata.combining(a[0]) for x in text for b, a, _ in self.root.entries(ord(x)))
            more = tuple(ces[1:])
            if more and not slow and more not in where:
                where[more] = len(pool)
                pool += more
            first.append(ces[0] if ces else 0)
            rest.append(7 if slow else where.get(more, 0) << 3 | len(more))
        return first, rest, pool

    def whole(self, w):
        r, s, second, third = self.root.ranks.of(w)
        return r << 46 | s << 31 | second << 13 | third

    def tables(self, locales):
        """(locale, type, order) for what a locale has not from its parent, the same with the usual types, the orders as (block, flags), and the
        blocks: those of the languages, and those with ideographs"""
        blocks, orders, own, types = ([], []), [], {}, list(self.TYPES)
        for o in self.list: # numbers and punctuation have the same places in all orders
            assert not o.moves or o.moves[0][1] == 0 and o.moves[0][0] > max(self.number, self.punctuation)
        for o in self.list:
            large = o.name in ("ja", "ko", "zh") and o.kind not in ("search", "searchjl")
            shifted, upper, backward = o.options & 0xC == 4, o.options & 0x300 == 0x300, bool(o.options & 0x800)
            if o.name not in locales.number:
                continue
            if o.block not in blocks[large]:
                blocks[large].append(o.block)
            order = blocks[large].index(o.block), [n for n, yes in (("kIdeographs", large), ("kSearch", o.parent), ("kIgnoresPunctuation", shifted),
                                                                    ("kUpperFirst", upper), ("kAccentsBackward", backward)) if yes]
            if order not in orders:
                orders.append(order)
            own.setdefault(o.name, {})[types.index(o.kind)] = orders.index(order)
        for name, kind in self.defaults.items():
            own.setdefault(name, {})["default"] = types.index(kind)
        assert orders[0] == (0, []) and len(orders) < 256

        def all_of(name): # the inheritance is that of the sorting data, which is not always that of the other texts: zh-Hant has zh above it
            up = self.parents.get(name) or locales.parent(name)
            return {**(all_of(up) if up and name != "root" else {}), **own.get(name, {})}
        rows = []
        for name, number in locales.number.items():
            mine, above = all_of(name), all_of(locales.parent(name)) if name != "root" else {}
            assert all(t in mine for t in above), name
            rows += [(number, t, o) for t, o in mine.items() if above.get(t) != o]
        return sorted(r for r in rows if r[1] != "default"), sorted((n, o) for n, t, o in rows if t == "default"), orders, blocks
