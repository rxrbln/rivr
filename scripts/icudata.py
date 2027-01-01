# Reads the resource bundles of ICU's data file icudt*l.dat (the layout is described in icu/source/common/uresdata.h)
# Copyright (C) 2027 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
import struct

LENGTH, KEYS_TOP, _, _, _, ATTRIBUTES, UNITS_TOP = range(7)
NO_FALLBACK, IS_POOL, USES_POOL = 1, 2, 4


class Alias(str):
    """The path of a value that stands elsewhere, as /LOCALE/calendar/generic"""


class Package:
    def __init__(self, path):
        self.data = open(path, "rb").read()
        size, magic = struct.unpack_from("<HH", self.data, 0)
        if magic != 0x27DA or self.data[8:12] != b"\0\0\2\0" or self.data[12:16] != b"CmnD":
            raise SystemExit(f"{path}: no little endian data file of ICU")
        count, = struct.unpack_from("<I", self.data, size)
        entries = [struct.unpack_from("<II", self.data, size + 4 + 8 * i) for i in range(count)]
        self.files = {}
        for i, (name, start) in enumerate(entries):
            end = entries[i + 1][1] if i + 1 < count else len(self.data) - size
            name = self.data[size + name:self.data.index(b"\0", size + name)].decode()
            self.files[name.split("/", 1)[1]] = (size + start, size + end)
        self.bundles, self.pools = {}, {}

    def bytes(self, name):
        a, b = self.files[name]
        return self.data[a:b]

    def names(self, tree):
        """The locales that have a bundle in a tree: "" or "curr/" """
        skip = {"pool", "res_index", "supplementalData", "tzdbNames", "ucadata"}
        found = (n[len(tree):-4] for n in self.files if n.startswith(tree) and n.endswith(".res"))
        return {n for n in found if "/" not in n and n not in skip and (n == "root" or n.split("_")[0].islower() and len(n.split("_")[0]) in (2, 3))}

    def has(self, tree, name):
        return f"{tree}{name}.res" in self.files

    def get(self, tree, name):
        """The whole bundle as dicts, lists, strings and numbers"""
        key = (tree, name)
        if key not in self.bundles:
            self.bundles[key] = Bundle(self, tree, name).root
        return self.bundles[key]

    def pool(self, tree):
        if tree not in self.pools:
            self.pools[tree] = Bundle(self, tree, "pool")
        return self.pools[tree]


class Bundle:
    def __init__(self, package, tree, name):
        d = package.bytes(f"{tree}{name}.res")
        head, = struct.unpack_from("<H", d, 0)
        if d[12:16] != b"ResB" or d[16] < 2:
            raise SystemExit(f"{tree}{name}: not a bundle of format 2 or later")
        self.d = d = d[head:]
        index = struct.unpack_from(f"<{struct.unpack_from('<I', d, 4)[0] & 0xff}I", d, 4)
        self.index, self.keys_top, attributes = index, index[KEYS_TOP] * 4, index[ATTRIBUTES]
        self.units = d[index[KEYS_TOP] * 4:index[UNITS_TOP] * 4]
        self.keys = d[4 + 4 * len(index):self.keys_top]
        self.own_keys = self.keys_top if index[KEYS_TOP] > 1 + len(index) else 0
        self.pool = package.pool(tree) if attributes & USES_POOL else None
        self.limit = (index[LENGTH] >> 8) | (attributes & 0xf000) << 12
        self.limit16 = attributes >> 16
        self.root = {} if attributes & IS_POOL else self.value(struct.unpack_from("<I", d, 0)[0])
        if not attributes & IS_POOL:
            self.root["%%alone"] = bool(attributes & NO_FALLBACK)

    def key(self, offset, is32=False):
        where, at = self.d, offset
        if is32 and offset >> 31:
            where, at = self.pool.keys, offset & 0x7fffffff
        elif not is32 and offset >= self.own_keys:
            where, at = self.pool.keys, offset - self.own_keys
        return where[at:where.index(b"\0", at)].decode()

    def text(self, at, limit):
        units = self.units
        if at < limit:
            units = self.pool.units
        elif self.pool:
            at -= limit
        unit = lambda i: units[2 * i] | units[2 * i + 1] << 8
        first = unit(at)
        if not 0xDC00 <= first <= 0xDFFF:
            end = at
            while unit(end):
                end += 1
            return self.wide(units[2 * at:2 * end])
        if first < 0xDFEF:
            size, at = first & 0x3ff, at + 1
        elif first < 0xDFFF:
            size, at = (first - 0xDFEF) << 16 | unit(at + 1), at + 2
        else:
            size, at = unit(at + 1) << 16 | unit(at + 2), at + 3
        return self.wide(units[2 * at:2 * (at + size)])

    @staticmethod
    def wide(data):
        return data.decode("utf-16-le", "surrogatepass")

    def value(self, r):
        d, kind, offset = self.d, r >> 28, r & 0x0fffffff
        at = offset * 4
        read = lambda fmt, where=d, pos=at: struct.unpack_from("<" + fmt, where, pos)
        if kind in (0, 3):
            text = self.wide(d[at + 4:at + 4 + 2 * read("i")[0]]) if offset else ""
            return Alias(text) if kind == 3 else text
        if kind == 1:
            return d[at + 4:at + 4 + read("i")[0]] if offset else b""
        if kind == 6:
            return self.text(offset, self.limit)
        if kind == 7:
            return offset - (1 << 28) if offset >> 27 else offset
        if kind == 14:
            return list(read(f"{read('i')[0]}i", d, at + 4)) if offset else []
        if kind == 8:
            return [self.value(x) for x in read(f"{read('i')[0]}I", d, at + 4)] if offset else []
        if kind == 9:
            count, = read("H", self.units, 2 * offset)
            return [self.text(x, self.limit16) for x in read(f"{count}H", self.units, 2 * offset + 2)]
        if kind == 2:
            count = read("H")[0] if offset else 0
            keys, values = read(f"{count}H", d, at + 2), at + 2 + 2 * count + (0 if count & 1 else 2)
            return {self.key(k): self.value(v) for k, v in zip(keys, read(f"{count}I", d, values))}
        if kind == 4:
            count = read("i")[0] if offset else 0
            return {self.key(k, True): self.value(v) for k, v in zip(read(f"{count}I", d, at + 4), read(f"{count}I", d, at + 4 + 4 * count))}
        if kind == 5:
            count, = read("H", self.units, 2 * offset)
            keys, values = (read(f"{count}H", self.units, 2 * offset + 2 + 2 * count * i) for i in range(2))
            return {self.key(k): self.text(v, self.limit16) for k, v in zip(keys, values)}
        raise SystemExit(f"resource of the unknown kind {kind}")
