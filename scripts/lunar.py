# The years of the Chinese calendar and of its Korean form, from the positions of the sun and the moon
# Copyright (C) 2027 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
"""The formulas are those of J. Meeus, Astronomical Algorithms, chapters 25 and 49; the rules those of GB/T 33661-2017"""
import functools
import math

MONTH = 29.530588861
UNIX = 2440587.5  # the Julian date of 1970
# Chapter 49: amplitude, power of the eccentricity, and the multiples of the anomalies of the sun and of the moon and of its latitude
NEW_MOON = [(-.40720, 0, 0, 1, 0), (.17241, 1, 1, 0, 0), (.01608, 0, 0, 2, 0), (.01039, 0, 0, 0, 2), (.00739, 1, -1, 1, 0), (-.00514, 1, 1, 1, 0),
            (.00208, 2, 2, 0, 0), (-.00111, 0, 0, 1, -2), (-.00057, 0, 0, 1, 2), (.00056, 1, 1, 2, 0), (-.00042, 0, 0, 3, 0), (.00042, 1, 1, 0, 2),
            (.00038, 1, 1, 0, -2), (-.00024, 1, -1, 2, 0), (-.00007, 0, 2, 1, 0), (.00004, 0, 0, 2, -2), (.00004, 0, 3, 0, 0), (.00003, 0, 1, 1, -2),
            (.00003, 0, 0, 2, 2), (-.00003, 0, 1, 1, 2), (.00003, 0, -1, 1, 2), (-.00002, 0, -1, 1, -2), (-.00002, 0, 1, 3, 0), (.00002, 0, 0, 4, 0)]
PLANETS = [(299.77, .107408, .000325), (251.88, .016321, .000165), (251.83, 26.651886, .000164), (349.42, 36.412478, .000126),
           (84.66, 18.206239, .000110), (141.74, 53.303771, .000062), (207.14, 2.453732, .000060), (154.84, 7.306860, .000056),
           (34.52, 27.261239, .000047), (207.19, .121824, .000042), (291.34, 1.844379, .000040), (161.72, 24.198154, .000037),
           (239.56, 25.513099, .000035), (331.55, 3.592518, .000023)]


def polynomial(x, *factors):
    return functools.reduce(lambda sum, factor: sum * x + factor, reversed(factors), 0.0)


def sine(degrees):
    return math.sin(math.radians(degrees))


def dynamical(year):
    """The days that the time of the formulas is ahead of universal time (Espenak and Meeus; a line since 2005)"""
    for before, origin, *factors in ((1920, 1900, -2.79, 1.494119, -.0598939, .0061966, -.000197), (1941, 1920, 21.20, .84493, -.0761, .0020936),
                                     (1961, 1950, 29.07, .407, -1 / 233, 1 / 2547), (1986, 1975, 45.45, 1.067, -1 / 260, -1 / 718),
                                     (2005, 2000, 63.86, .3345, -.060374, .0017275, .000651814, .00002373599), (2030, 2005, 64, .3), (9999, 2030, 72, .35)):
        if year < before:
            return polynomial(year - origin, *factors) / 86400


@functools.lru_cache(None)
def new_moon(k):
    """In days since 1970, universal time"""
    t = k / 1236.85
    out = 2451550.09766 + MONTH * k + polynomial(t, 0, 0, .00015437, -.00000015, .00000000073)
    eccentricity = polynomial(t, 1, -.002516, -.0000074)
    sun = 2.5534 + 29.10535670 * k + polynomial(t, 0, 0, -.0000014, -.00000011)
    moon = 201.5643 + 385.81693528 * k + polynomial(t, 0, 0, .0107582, .00001238, -.000000058)
    latitude = 160.7108 + 390.67050284 * k + polynomial(t, 0, 0, -.0016118, -.00000227, .000000011)
    node = 124.7746 - 1.56375588 * k + polynomial(t, 0, 0, .0020672, .00000215)
    out += sum(a * eccentricity ** e * sine(s * sun + m * moon + f * latitude) for a, e, s, m, f in NEW_MOON) - .00017 * sine(node)
    out += sum(a * sine(start + rate * k - (.009173 * t * t if i == 0 else 0)) for i, (start, rate, a) in enumerate(PLANETS))
    return out - UNIX - dynamical(2000 + k / 12.3685)


def longitude(day):
    """Of the sun, as it is seen"""
    t = (day + UNIX - 2451545) / 36525
    t += dynamical(2000 + t * 100) / 36525
    anomaly = polynomial(t, 357.52911, 35999.05029, -.0001537)
    centre = polynomial(t, 1.914602, -.004817, -.000014) * sine(anomaly) + polynomial(t, .019993, -.000101) * sine(2 * anomaly) + .000289 * sine(3 * anomaly)
    return polynomial(t, 280.46646, 36000.76983, .0003032) + centre - .00569 - .00478 * sine(125.04 - 1934.136 * t)


@functools.lru_cache(None)
def term(n):
    """When the longitude is a multiple of 30 degrees; 0 is the spring of 2000"""
    day = 11036 + n * 365.2422 / 12
    for _ in range(8):
        day -= (longitude(day) - 360 - n * 30) * 365.2422 / 360
    return day


def years(first, last, zone):
    """Of each year its first day, the lengths of its months and the place of the leap month from 1, or 0. `zone` gives the local time of a day"""
    local = lambda day: math.floor(day + zone(day))
    start = lambda k: local(new_moon(k))

    @functools.lru_cache(None)
    def winter(year):
        """The month 11 has the winter solstice"""
        day = local(term((year - 2000) * 12 + 9))
        k = math.floor((day - 10962) / MONTH) - 1
        while start(k + 1) <= day:
            k += 1
        return k

    def months(year):
        """From month 11 of the year before on: the moon and whether it is a leap month"""
        begin, end = winter(year - 1), winter(year)
        leap = None
        if end - begin == 13:
            terms = {local(term(n)) for n in range((year - 2001) * 12 + 8, (year - 2000) * 12 + 11)}
            leap = next(k for k in range(begin + 1, end) if not any(start(k) <= t < start(k + 1) for t in terms))
        return [(k, k == leap) for k in range(begin, end)]

    for year in range(first, last + 1):
        both = months(year) + months(year + 1)
        common = [i for i, (_, leap) in enumerate(both) if not leap]
        of_year = both[common[2]:common[14]]
        sizes = [start(k + 1) - start(k) for k, _ in of_year]
        yield start(of_year[0][0]), sizes, next((i + 1 for i, (_, leap) in enumerate(of_year) if leap), 0)


def chinese(day):
    """The time of Peking, since 1929 that of 120 degrees east"""
    return (8 if day >= -14975 else 7 + 45 / 60 + 40 / 3600) / 24


def korean(day):
    """Korea had the calendar of China up to 1911"""
    return 9 / 24 if day >= -21185 else chinese(day)
