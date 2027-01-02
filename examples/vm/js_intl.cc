// rivr - JavaScript Date and Intl
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Complete Date Builtin (Hinnant Civil Calendar + Local/UTC + ISO-8601) ---

DateParts utcPartsFromMs(double t) {
  int64_t msTot = (int64_t)t;
  int64_t days = msTot >= 0 ? msTot / 86400000LL : (msTot - 86399999LL) / 86400000LL;
  int64_t rem = msTot - days * 86400000LL;
  int32_t y = 0, m = 0, d = 0;
  vmCivilFromDays(days, y, m, d);
  int wday = (int)((days + 4) % 7);
  if (wday < 0)
    wday += 7;
  DateParts p;
  p.year = y;
  p.month = m - 1;
  p.day = d;
  p.wday = wday;
  p.ms = (int)(rem % 1000);
  rem /= 1000;
  p.sec = (int)(rem % 60);
  rem /= 60;
  p.min = (int)(rem % 60);
  p.hour = (int)(rem / 60);
  return p;
}

// The zone of the system, read once for each setting of TZ. Null if it has no name: then the C library knows its rules
const VmTimeZone* systemZone() {
  thread_local struct {
    bool known = false;
    std::string tz;
    std::shared_ptr<const VmTimeZone> zone;
  } last;
  const char* const tz = getenv("TZ");
  const std::string_view set = tz ? tz : "/";
  if (!last.known || last.tz != set) {
    last.known = true;
    last.tz = set;
    last.zone = VmTimeZone::findSystem();
  }
  return last.zone.get();
}

VmTimeZone::Offset localZoneOffset(double t) {
  const double sec = std::floor(t / 1000.0);
  if (const VmTimeZone* zone = systemZone())
    return zone->at((int64_t)sec);
  std::time_t tt = (std::time_t)sec;
  std::tm lt{};
  if (!localtime_r(&tt, &lt))
    return {0, false, "UTC"};
#ifdef _WIN32
  return {(int)(_mkgmtime(&lt) - tt), lt.tm_isdst > 0, ""};
#else
  return {(int)lt.tm_gmtoff, lt.tm_isdst > 0, lt.tm_zone ? lt.tm_zone : ""};
#endif
}

auto DateReader::scan() -> Tok {
  if (pos >= s.size())
    return {};
  size_t st = pos;
  char c = s[pos];
  if (c >= '0' && c <= '9') {
    while (pos < s.size() && s[pos] == '0')
      pos++;
    int v = 0;
    for (int digits = 0; pos < s.size() && s[pos] >= '0' && s[pos] <= '9'; pos++)
      if (digits++ < 9)
        v = v * 10 + (s[pos] - '0');
    return {Num, v, (int)(pos - st)};
  }
  if (c == ':' || c == '-' || c == '+' || c == '.' || c == ')')
    return pos++, Tok{Sym, c, 1};
  if (c >= 'A') {
    std::string w;
    for (; pos < s.size() && s[pos] >= 'A'; pos++)
      w.push_back(s[pos] <= 'Z' ? (char)(s[pos] + 32) : s[pos]);
    static constexpr const char* kMonths = "janfebmaraprmayjunjulaugsepoctnovdec";
    static constexpr struct {
      const char* name;
      Kind kind;
      int val;
    } kWords[] = {{"am", AmPm, 0}, {"pm", AmPm, 12}, {"ut", Zone, 0}, {"utc", Zone, 0}, {"z", Zone, 0}, {"gmt", Zone, 0}, {"cdt", Zone, -5}, {"cst", Zone, -6}, {"edt", Zone, -4}, {"est", Zone, -5}, {"mdt", Zone, -6}, {"mst", Zone, -7}, {"pdt", Zone, -7}, {"pst", Zone, -8}, {"t", TimeSep, 0}};
    const int len = (int)w.size();
    for (int m = 0; m < 12 && len >= 3; m++)
      if (w.compare(0, 3, kMonths + m * 3, 3) == 0)
        return {Month, m + 1, len};
    for (const auto& k : kWords)
      if (w == k.name)
        return {k.kind, k.val, len};
    return {Word, 0, len};
  }
  if (isSpace(c)) {
    while (pos < s.size() && isSpace(s[pos]))
      pos++;
    return {Space, 0, (int)(pos - st)};
  }
  pos++;
  if (c == '(')
    for (int depth = 1; depth > 0 && pos < s.size(); pos++)
      depth += s[pos] == '(' ? 1 : s[pos] == ')' ? -1
                                                 : 0;
  return {Other, 0, 1};
}

// False if the text is neither form; `t` is the token where the second form goes on
bool DateReader::readIso(Tok& t) {
  auto other = [&] {
    t = next();
    return true;
  };
  if (cur.sign()) {
    Tok sg = next();
    if (!cur.fixed(6, 0, 999999) || (sg.is('-') && cur.val == 0)) {
      t = sg;
      return true;
    }
    const int y = next().val;
    day.push_back(sg.is('-') ? -y : y);
  } else if (cur.fixed(4, 0, 9999)) {
    day.push_back(next().val);
  } else {
    return other();
  }
  for (int hi : {12, 31}) {
    if (!skip('-'))
      break;
    if (!cur.fixed(2, 1, hi))
      return other();
    day.push_back(next().val);
  }
  if (cur.kind != TimeSep) {
    if (cur.kind != End)
      return other();
    setZone(0);
    iso = true;
    return true;
  }
  next();
  if (!cur.fixed(2, 0, 24))
    return false;
  const int maxMin = cur.val == 24 ? 0 : 59;
  time.push_back(next().val);
  if (!skip(':') || !cur.fixed(2, 0, maxMin))
    return false;
  time.push_back(next().val);
  if (skip(':')) {
    if (!cur.fixed(2, 0, maxMin))
      return false;
    time.push_back(next().val);
    if (skip('.')) {
      if (cur.kind != Num || (!maxMin && cur.val > 0))
        return false;
      time.push_back(millis(next()));
    }
  }
  if (cur.isZ()) {
    next();
    setZone(0);
  } else if (cur.sign()) {
    zoneSign = next().is('-') ? -1 : 1;
    if (cur.kind == Num && cur.len == 4) {
      const int hm = next().val;
      zoneH = hm / 100;
      zoneM = hm % 100;
    } else {
      if (!cur.fixed(2, 0, 23))
        return false;
      zoneH = next().val;
      if (!skip(':') || !cur.fixed(2, 0, 59))
        return false;
      zoneM = next().val;
    }
    if (zoneH > 23 || zoneM > 59)
      return false;
  }
  iso = true;
  return cur.kind == End;
}

bool DateReader::readRest(Tok t) {
  bool sawNum = !day.empty();
  for (; t.kind != End; t = next()) {
    if (t.kind == Num) {
      sawNum = true;
      const int n = t.val;
      if (skip(':')) {
        if (skip(':')) {  // hh:: is hh:00:
          if (!time.empty())
            return false;
          time = {n, 0};
        } else {
          if (time.size() >= 4)
            return false;
          time.push_back(n);
          skip('.');
        }
      } else if (cur.is('.') && timeExpects(n)) {
        next();
        time.push_back(n);
        if (cur.kind != Num)
          return false;
        endTime(millis(next()));
      } else if (zoneH != NONE && zoneM == NONE && n < 60) {
        zoneM = n;
      } else if (timeExpects(n)) {
        endTime(n);
        if (cur.kind != End && cur.kind != Space && !cur.isZ() && !cur.sign())
          return false;
      } else {
        if (day.size() >= 3)
          return false;
        day.push_back(n);
        skip('-');
      }
    } else if (t.kind == AmPm && !time.empty()) {
      halfDay = t.val;
    } else if (t.kind == Month) {
      month = t.val;
      skip('-');
    } else if (t.kind == Zone && sawNum) {
      setZone(t.val);
    } else if (t.kind == AmPm || t.kind == Zone || t.kind == TimeSep || t.kind == Word) {
      // Other words may only stand before the first number, and not next to it
      if (sawNum || cur.kind == Num)
        return false;
    } else if (t.sign() && ((zoneH == 0 && zoneM == 0) || !time.empty())) {
      zoneSign = t.is('-') ? -1 : 1;
      const Tok o = cur.kind == Num ? next() : Tok{};
      sawNum = true;
      if (cur.is(':')) {
        zoneH = o.val;
        zoneM = NONE;
      } else if (o.len == 1 || o.len == 2) {
        zoneH = o.val;
        zoneM = 0;
      } else if (o.len == 3 || o.len == 4) {
        zoneH = o.val / 100;
        zoneM = o.val % 100;
      } else {
        return false;
      }
    } else if ((t.sign() || t.is(')')) && sawNum) {
      return false;
    }
  }
  return true;
}

double DateReader::value() {
  if (day.empty())
    return std::nan("");
  day.resize(3, 1);
  auto isDay = [](int n) { return n >= 1 && n <= 31; };
  int y = 0, m = month, d = 0;
  if (month == NONE) {
    const bool ymd = iso || !isDay(day[0]);
    y = day[ymd ? 0 : 2];
    m = day[ymd ? 1 : 0];
    d = day[ymd ? 2 : 1];
  } else {
    const bool yearFirst = !isDay(day[0]);
    y = day[yearFirst ? 0 : 1];
    d = day[yearFirst ? 1 : 0];
  }
  if (!iso && y >= 0 && y < 100)
    y += y < 50 ? 2000 : 1900;
  if (m < 1 || m > 12 || !isDay(d))
    return std::nan("");
  time.resize(4, 0);
  int h = time[0];
  if (halfDay != NONE) {
    if (h > 12)
      return std::nan("");
    h = h % 12 + halfDay;
  }
  const bool midnight = h == 24 && !time[1] && !time[2] && !time[3];
  if ((h > 23 || time[1] > 59 || time[2] > 59 || time[3] > 999) && !midnight)
    return std::nan("");
  if (zoneSign == NONE)
    return makeLocalMs(y, m - 1, d, h, time[1], time[2], time[3]);
  const double off = zoneSign * ((zoneH == NONE ? 0 : zoneH) * 60.0 + (zoneM == NONE ? 0 : zoneM)) * 60000.0;
  return dateTimeClip((double)daysFromCivil(y, m, d) * 864e5 + h * 36e5 + time[1] * 6e4 + time[2] * 1e3 + time[3] - off);
}

std::string formatIsoDate(double t) {
  DateParts p = utcPartsFromMs(t);
  char buf[64];
  if (p.year < 0 || p.year > 9999) {
    char sign = p.year < 0 ? '-' : '+';
    int64_t ay = p.year < 0 ? -p.year : p.year;
    snprintf(buf, sizeof buf, "%c%06lld-%02d-%02dT%02d:%02d:%02d.%03dZ",
             sign, (long long)ay, p.month + 1, p.day, p.hour, p.min, p.sec, p.ms);
  } else {
    snprintf(buf, sizeof buf, "%04lld-%02d-%02dT%02d:%02d:%02d.%03dZ",
             (long long)p.year, p.month + 1, p.day, p.hour, p.min, p.sec, p.ms);
  }
  return buf;
}

// The three forms of Date.prototype.toString(): 1 the day, 2 the time, 3 both
std::string formatLocalDate(double t, int parts) {
  if (std::isnan(t))
    return "Invalid Date";
  static const char* kDays[] = {"Sun", "Mon", "Tue", "Wed", "Thu", "Fri", "Sat"};
  static const char* kMons[] = {"Jan", "Feb", "Mar", "Apr", "May", "Jun", "Jul", "Aug", "Sep", "Oct", "Nov", "Dec"};
  DateParts p = localPartsFromMs(t);
  char buf[96];
  std::string out;
  if (parts & 1) {
    snprintf(buf, sizeof buf, "%s %s %02d %s%04lld", kDays[p.wday], kMons[p.month], p.day, p.year < 0 ? "-" : "",
             (long long)std::abs(p.year));
    out = buf;
  }
  if (parts & 2) {
    double local = (double)daysFromCivil(p.year, p.month + 1, p.day) * 864e5 + p.hour * 36e5 + p.min * 6e4 + p.sec * 1e3 + p.ms;
    int off = (int)std::trunc((local - t) / 6e4), a = std::abs(off);
    snprintf(buf, sizeof buf, "%s%02d:%02d:%02d GMT%c%02d%02d", out.empty() ? "" : " ", p.hour, p.min, p.sec, off < 0 ? '-' : '+', a / 60, a % 60);
    out += buf;
    out += " (" + localZoneName(t) + ")";
  }
  return out;
}

JSVal natDateCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (th != JS_TRUE)
    return fromPtr(TAG_STR, rt->newString(formatLocalDate(nowUtcMs(), 3)));
  double ms = 0.0;
  if (n == 0) {
    ms = nowUtcMs();
  } else if (n == 1) {
    if (auto* d = asNativeVal<JSDate, NK_DATE>(a[0]))
      ms = d->ms;
    else if (JSVal v = rt->toPrimitive(a[0], "default"); isTag(v, TAG_STR))
      ms = parseDateString(strView(asPtr<JSString>(v)));
    else
      ms = dateTimeClip(rt->toNumberVal(v));
  } else {
    double y = rt->toNumberVal(a[0]);
    double m = rt->toNumberVal(a[1]);
    double d = n > 2 ? rt->toNumberVal(a[2]) : 1.0;
    double h = n > 3 ? rt->toNumberVal(a[3]) : 0.0;
    double mn = n > 4 ? rt->toNumberVal(a[4]) : 0.0;
    double s = n > 5 ? rt->toNumberVal(a[5]) : 0.0;
    double msv = n > 6 ? rt->toNumberVal(a[6]) : 0.0;
    ms = makeLocalMs(fullYear(y), m, d, h, mn, s, msv);
  }
  JSObject* o = rt->newObject(0, rt->dateProto);
  attachNative<JSDate, NK_DATE>(o, JSDate{ms});
  return fromPtr(TAG_OBJ, o);
}

JSVal dateGetHelper(JSRuntime* rt, JSVal th, bool isUtc, int field) {
  double t = requireDate(rt, th)->ms;
  if (std::isnan(t))
    return fromNum(std::nan(""));
  DateParts p = isUtc ? utcPartsFromMs(t) : localPartsFromMs(t);
  static constexpr double kZero = 0.0;
  (void)kZero;
  int64_t v = field == 0   ? p.year
              : field == 1 ? p.month
              : field == 2 ? p.day
              : field == 3 ? p.wday
              : field == 4 ? p.hour
              : field == 5 ? p.min
              : field == 6 ? p.sec
                           : p.ms;
  return fromNum((double)v);
}

JSVal dateSetHelper(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool isUtc, int startField) {
  // startField: 0=year, 1=month, 2=date, 3=hours, 4=min, 5=sec, 6=ms
  auto* d = requireDate(rt, th);
  double vals[7];
  if (n == 0) {
    d->ms = std::nan("");
    return fromNum(d->ms);
  }
  const double t = d->ms;
  const bool invalid = std::isnan(t);
  DateParts p = invalid ? utcPartsFromMs(0.0) : isUtc ? utcPartsFromMs(t) : localPartsFromMs(t); // +0 is a local time
  vals[0] = (double)p.year;
  vals[1] = (double)p.month;
  vals[2] = (double)p.day;
  vals[3] = (double)p.hour;
  vals[4] = (double)p.min;
  vals[5] = (double)p.sec;
  vals[6] = (double)p.ms;
  int maxArgs = (startField == 0) ? 3 : (startField == 1) ? 2
                                    : (startField == 2)   ? 1
                                                          : (7 - startField);
  for (int i = 0; i < (int)n && i < maxArgs; i++) {
    vals[startField + i] = rt->toNumberVal(a[i]);
  }
  if (invalid && startField != 0)
    return fromNum(std::nan(""));
  d->ms = isUtc ? makeUtcMs(vals[0], vals[1], vals[2], vals[3], vals[4], vals[5], vals[6])
                : makeLocalMs(vals[0], vals[1], vals[2], vals[3], vals[4], vals[5], vals[6]);
  return fromNum(d->ms);
}

// --- Core Intl Builtins (Locale, getCanonicalLocales, supportedValuesOf, NumberFormat, DateTimeFormat, Collator, PluralRules) ---

[[gnu::noinline, gnu::cold]] bool intlIsAscAlpha(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z');
}

[[gnu::noinline, gnu::cold]] bool intlIsAscDigit(char c) {
  return c >= '0' && c <= '9';
}

[[gnu::noinline, gnu::cold]] bool intlIsAscAlnum(char c) {
  return intlIsAscAlpha(c) || intlIsAscDigit(c);
}

[[gnu::noinline, gnu::cold]] bool intlAllAlpha(std::string_view s) {
  for (char c : s)
    if (!intlIsAscAlpha(c))
      return false;
  return !s.empty();
}

[[gnu::noinline, gnu::cold]] bool intlAllDigit(std::string_view s) {
  for (char c : s)
    if (!intlIsAscDigit(c))
      return false;
  return !s.empty();
}

[[gnu::noinline, gnu::cold]] std::string intlToLower(std::string_view s) {
  std::string out(s);
  for (char& c : out)
    if (c >= 'A' && c <= 'Z')
      c = (char)(c + 32);
  return out;
}

[[gnu::noinline, gnu::cold]] std::string intlToUpper(std::string_view s) {
  std::string out(s);
  for (char& c : out)
    if (c >= 'a' && c <= 'z')
      c = (char)(c - 32);
  return out;
}

[[gnu::noinline, gnu::cold]] std::string intlToTitle(std::string_view s) {
  std::string out = intlToLower(s);
  if (!out.empty() && out[0] >= 'a' && out[0] <= 'z')
    out[0] = (char)(out[0] - 32);
  return out;
}

[[gnu::noinline, gnu::cold]] bool intlIsLangSubtag(std::string_view s) {
  return ((s.size() >= 2 && s.size() <= 3) || (s.size() >= 5 && s.size() <= 8)) && intlAllAlpha(s);
}

[[gnu::noinline, gnu::cold]] bool intlIsScriptSubtag(std::string_view s) {
  return s.size() == 4 && intlAllAlpha(s);
}

[[gnu::noinline, gnu::cold]] bool intlIsRegionSubtag(std::string_view s) {
  return (s.size() == 2 && intlAllAlpha(s)) || (s.size() == 3 && intlAllDigit(s));
}

[[gnu::noinline, gnu::cold]] bool intlIsVariantSubtag(std::string_view s) {
  return (s.size() >= 5 && s.size() <= 8) || (s.size() == 4 && intlIsAscDigit(s[0]));
}

[[gnu::noinline, gnu::cold]] bool intlIsUKeySubtag(std::string_view s) {
  return s.size() == 2 && intlIsAscAlnum(s[0]) && intlIsAscAlpha(s[1]);
}

[[gnu::noinline, gnu::cold]] bool intlIsUValStr(std::string_view s) {
  if (s.empty())
    return false;
  size_t pos = 0;
  while (pos <= s.size()) {
    size_t dash = s.find('-', pos);
    std::string_view sub = (dash == std::string_view::npos) ? s.substr(pos) : s.substr(pos, dash - pos);
    if (sub.size() < 3 || sub.size() > 8)
      return false;
    for (char c : sub)
      if (!intlIsAscAlnum(c))
        return false;
    if (dash == std::string_view::npos)
      break;
    pos = dash + 1;
  }
  return true;
}

// Extension -t-: the language that a text comes from, then fields whose names end in a digit
[[gnu::cold]] bool intlTransformFields(const std::vector<std::string>& parts, size_t& k, size_t end, std::vector<std::string>& to) {
  const auto isField = [&](size_t i) { return parts[i].size() == 2 && intlIsAscAlpha(parts[i][0]) && intlIsAscDigit(parts[i][1]); };
  std::string from;
  for (; k < end && !isField(k); k++)
    from += (from.empty() ? "" : "-") + parts[k];
  if (!from.empty()) {
    JSIntlLocale tag;
    if (!parseBcp47Locale(from, tag))
      return false;
    to.push_back(intlToLower(tag.baseName));
  }
  std::vector<std::pair<std::string, std::string>> fields;
  while (k < end) {
    std::string name = intlToLower(parts[k++]), value;
    for (; k < end && parts[k].size() > 2; k++)
      value += (value.empty() ? "" : "-") + intlToLower(parts[k]);
    if (value.empty() || (k < end && !isField(k)))
      return false;
    value = intl::canonical_value(name, value);
    fields.emplace_back(std::move(name), std::move(value));
  }
  std::sort(fields.begin(), fields.end());
  for (const auto& [name, value] : fields) {
    to.push_back(name);
    to.push_back(value);
  }
  return true;
}

[[gnu::noinline, gnu::cold]] bool parseBcp47Locale(std::string_view input, JSIntlLocale& out) {
  out = JSIntlLocale{};
  if (input.empty())
    return false;
  for (char c : input)
    if (c != '-' && !intlIsAscAlnum(c))
      return false;
  std::vector<std::string> parts;
  size_t pos = 0;
  while (pos <= input.size()) {
    size_t dash = input.find('-', pos);
    std::string_view sub = (dash == std::string_view::npos) ? input.substr(pos) : input.substr(pos, dash - pos);
    if (sub.empty())
      return false;
    parts.emplace_back(sub);
    if (dash == std::string_view::npos)
      break;
    pos = dash + 1;
  }
  size_t idx = 0;
  if (!intlIsLangSubtag(parts[idx]))
    return false;
  out.language = intlToLower(parts[idx++]);
  if (idx < parts.size() && intlIsScriptSubtag(parts[idx]))
    out.script = intlToTitle(parts[idx++]);
  if (idx < parts.size() && intlIsRegionSubtag(parts[idx]))
    out.region = intlToUpper(parts[idx++]);
  while (idx < parts.size() && intlIsVariantSubtag(parts[idx])) {
    std::string v = intlToLower(parts[idx++]);
    for (const auto& prev : out.variants)
      if (prev == v)
        return false;
    out.variants.push_back(std::move(v));
  }
  intl::canonicalize(out);

  uint64_t seenSingletons = 0;
  while (idx < parts.size()) {
    if (parts[idx].size() != 1)
      return false;
    char sg = parts[idx][0];
    if (sg >= 'A' && sg <= 'Z')
      sg = (char)(sg + 32);
    idx++;
    if (sg == 'x') {
      if (idx >= parts.size())
        return false;
      while (idx < parts.size()) {
        if (parts[idx].empty() || parts[idx].size() > 8)
          return false;
        out.privUse.push_back(intlToLower(parts[idx++]));
      }
      break;
    }
    u32 bit = (sg >= '0' && sg <= '9') ? (u32)(sg - '0') : (u32)(10 + (sg - 'a'));
    if (seenSingletons & (1ULL << bit))
      return false;
    seenSingletons |= (1ULL << bit);
    size_t extStart = idx;
    while (idx < parts.size() && parts[idx].size() > 1) {
      if (parts[idx].size() > 8)
        return false;
      idx++;
    }
    if (idx == extStart)
      return false;
    if (sg == 'u') {
      size_t k = extStart;
      while (k < idx && parts[k].size() >= 3) {
        std::string attr = intlToLower(parts[k++]);
        if (std::find(out.uAttrs.begin(), out.uAttrs.end(), attr) == out.uAttrs.end())
          out.uAttrs.push_back(std::move(attr));
      }
      std::sort(out.uAttrs.begin(), out.uAttrs.end());
      while (k < idx) {
        if (!intlIsUKeySubtag(parts[k]))
          return false;
        std::string key = intlToLower(parts[k++]);
        std::string val;
        while (k < idx && parts[k].size() >= 3) {
          if (!val.empty())
            val.push_back('-');
          val += intlToLower(parts[k++]);
        }
        val = intl::canonical_value(key, val);
        if (val == "true")
          val.clear();
        if (!out.findUKey(key))
          out.uKeys.emplace_back(std::move(key), std::move(val));
      }
      std::sort(out.uKeys.begin(), out.uKeys.end(),
                [](const auto& a, const auto& b) { return a.first < b.first; });
    } else {
      std::vector<std::string> subs;
      size_t k = extStart;
      if (sg == 't' && !intlTransformFields(parts, k, idx, subs))
        return false;
      for (; k < idx; k++)
        subs.push_back(intlToLower(parts[k]));
      out.otherExts.emplace_back(sg, std::move(subs));
    }
  }
  std::sort(out.otherExts.begin(), out.otherExts.end(),
            [](const auto& a, const auto& b) { return a.first < b.first; });
  out.rebuildStrings();
  return true;
}

[[gnu::noinline, gnu::cold]] std::string canonicalizeBcp47Tag(JSRuntime* rt, std::string_view raw) {
  OnFrame<JSIntlLocale> loc(rt);
  if (!parseBcp47Locale(raw, loc))
    rt->throwRangeError("Invalid language tag: " + std::string(raw));
  return loc.tag;
}

[[gnu::noinline, gnu::cold]] std::vector<std::string> canonicalizeLocaleList(JSRuntime* rt, JSVal locales) {
  OnFrame<std::vector<std::string>> seen(rt);
  if (locales == JS_UNDEF)
    return seen;
  auto addTag = [&](const std::string& tag) {
    if (std::find(seen.begin(), seen.end(), tag) == seen.end())
      seen.push_back(tag);
  };
  if (isTag(locales, TAG_STR)) {
    addTag(canonicalizeBcp47Tag(rt, strView(asPtr<JSString>(locales))));
    return seen;
  }
  if (auto* loc = asNativeVal<JSIntlLocale, NK_INTL_LOCALE>(locales)) {
    addTag(loc->tag);
    return seen;
  }
  if (locales == JS_NULL)
    rt->throwTypeError("Cannot convert undefined or null to object");
  JSVal locRoot = isObjectLike(locales) ? locales : rt->boxPrimitive(locales);
  GcFrame gf{rt->gcTop, &locRoot, 1};
  rt->gcTop = &gf;
  double lenD = rt->toNumberVal(rt->getProp(locRoot, rt->propLength));
  int64_t len = (std::isnan(lenD) || lenD <= 0.0) ? 0 : (int64_t)std::min(lenD, 1000000.0);
  for (int64_t k = 0; k < len; k++) {
    bool present = false;
    JSVal kv = JS_UNDEF;
    if (isTag(locRoot, TAG_ARR)) {
      JSArray* arr = asPtr<JSArray>(locRoot);
      if ((uint64_t)k < arr->len && !rt->isArrHole(arr, (u32)k)) {
        present = true;
        kv = rt->arrGetAt(arr, (u32)k);
      } else {
        JSVal kKey = fromNum((double)k);
        present = (rt->evalBin(B_IN, kKey, locRoot) == JS_TRUE);
        if (present)
          kv = rt->getElem(locRoot, kKey);
      }
    } else {
      JSVal kKey = fromNum((double)k);
      present = (rt->evalBin(B_IN, kKey, locRoot) == JS_TRUE);
      if (present)
        kv = rt->getElem(locRoot, kKey);
    }
    if (!present)
      continue;
    if (!isTag(kv, TAG_STR) && !isObjectLike(kv)) {
      rt->gcTop = gf.prev;
      rt->throwTypeError("Language ID should be string or object");
    }
    if (auto* loc = asNativeVal<JSIntlLocale, NK_INTL_LOCALE>(kv)) {
      addTag(loc->tag);
    } else {
      std::string tagStr = rt->toString(kv);
      addTag(canonicalizeBcp47Tag(rt, tagStr));
    }
  }
  rt->gcTop = gf.prev;
  return seen;
}

[[gnu::noinline, gnu::cold]] JSVal natIntlGetCanonicalLocales(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::vector<std::string> list = canonicalizeLocaleList(rt, n > 0 ? a[0] : JS_UNDEF);
  JSArray* out = rt->newArray((u32)list.size());
  JSVal outV = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &outV, 1};
  rt->gcTop = &gf;
  for (u32 i = 0; i < (u32)list.size(); i++) {
    out->data[i] = fromPtr(TAG_STR, rt->newString(list[i]));
    out->flags |= ARR_HAS_HEAP;
  }
  rt->gcTop = gf.prev;
  return outV;
}

[[gnu::noinline, gnu::cold]] JSVal natIntlSupportedValuesOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const OnFrame<std::string> key(rt, strView(asPtr<JSString>(toStrVal(rt, n > 0 ? a[0] : JS_UNDEF))));
  std::vector<std::string_view> items;
  if (key == "calendar") {
    intl::each_text(intl::data::kCalendars, [&](size_t, std::string_view name) {
      if (name != "generic")
        items.push_back(name);
      return false;
    });
    std::sort(items.begin(), items.end());
  } else if (key == "collation") {
    intl::each_text(intl::data::kCollationTypes, [&](size_t i, std::string_view name) {
      const bool used = std::any_of(std::begin(intl::data::kCollations), std::end(intl::data::kCollations), [&](const auto& c) { return c.type == i; });
      if (used && i != intl::data::kStandardType && i != intl::data::kSearchType)
        items.push_back(name);
      return false;
    });
  } else if (key == "currency") {
    // Some of them have a name in few languages only
    intl::Locale english = intl::kRoot;
    intl::find_locale("en", english);
    const intl::DisplayNames names(english, intl::NameType::Currency, intl::Width::Long, false);
    for (size_t at = 0; at + 3 < countof(intl::data::kCurrencies); at += 3)
      if (const std::string_view code(intl::data::kCurrencies + at, 3); !names.of(code).empty())
        items.push_back(code);
  } else if (key == "numberingSystem") {
    for (const auto& system : intl::data::kSystems)
      items.emplace_back(system.name);
    std::sort(items.begin(), items.end());
  } else if (key == "timeZone") {
    intl::each_zone([&](std::string_view name) { items.push_back(name); });
    items.emplace_back("UTC");
    std::sort(items.begin(), items.end());
  } else if (key == "unit") {
    intl::each_text(intl::data::kUnits, [&](size_t i, std::string_view name) {
      if (i < intl::data::kSimpleUnits)
        items.push_back(name);
      return i >= intl::data::kSimpleUnits;
    });
  } else {
    rt->throwRangeError("Invalid key : " + key);
  }
  JSArray* out = rt->newArray(0);
  JSVal outV = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &outV, 1};
  rt->gcTop = &gf;
  for (const std::string_view item : items)
    rt->arrAppend(out, fromPtr(TAG_STR, rt->newString(item)));
  rt->gcTop = gf.prev;
  return outV;
}

[[gnu::noinline, gnu::cold]] JSVal makeIntlLocaleObj(JSRuntime* rt, JSIntlLocale loc) {
  JSObject* o = rt->newObject(0, rt->intlLocaleProto);
  attachNative<JSIntlLocale, NK_INTL_LOCALE>(o, std::move(loc));
  return fromPtr(TAG_OBJ, o);
}

[[gnu::noinline, gnu::cold]] JSVal natIntlLocaleCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || (!isTag(a[0], TAG_STR) && !isObjectLike(a[0])))
    rt->throwTypeError("First argument to Intl.Locale constructor can't be empty or missing");
  JSIntlLocale loc;
  if (auto* existing = asNativeVal<JSIntlLocale, NK_INTL_LOCALE>(a[0])) {
    loc = *existing;
  } else {
    std::string raw = rt->toString(a[0]);
    if (!parseBcp47Locale(raw, loc))
      rt->throwRangeError("Incorrect locale information provided");
  }
  if (n > 1 && a[1] != JS_UNDEF) {
    if (a[1] == JS_NULL)
      rt->throwTypeError("Cannot convert undefined or null to object");
    if (isObjectLike(a[1])) {
      JSVal optRoot = a[1];
      GcFrame gf{rt->gcTop, &optRoot, 1};
      rt->gcTop = &gf;
      auto readStr = [&](const char* k, std::string& dst) -> bool {
        JSVal v = rt->getProp(optRoot, rt->internProp(k));
        if (v == JS_UNDEF)
          return false;
        dst = rt->toString(v);
        return true;
      };
      std::string s;
      if (readStr("language", s)) {
        if (!intlIsLangSubtag(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("language is not a well-formed language value");
        }
        loc.language = intlToLower(s);
      }
      if (readStr("script", s)) {
        if (!intlIsScriptSubtag(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("script is not a well-formed script value");
        }
        loc.script = intlToTitle(s);
      }
      if (readStr("region", s)) {
        if (!intlIsRegionSubtag(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("region is not a well-formed region value");
        }
        loc.region = intlToUpper(s);
      }
      if (readStr("variants", s)) {
        loc.variants.clear();
        bool good = true;
        for (size_t at = 0, end; good && at <= s.size(); at = end + 1) {
          end = std::min(s.find('-', at), s.size());
          std::string one = intlToLower(s.substr(at, end - at));
          good = intlIsVariantSubtag(one) && std::find(loc.variants.begin(), loc.variants.end(), one) == loc.variants.end();
          loc.variants.push_back(std::move(one));
        }
        if (!good) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("variants is not a well-formed variants value");
        }
      }
      intl::canonicalize(loc);
      const auto setKey = [&](const char* key, std::string_view v) {
        const std::string value(intl::canonical_value(key, intlToLower(v)));
        loc.setUKey(key, value == "true" ? "" : value);
      };
      if (readStr("calendar", s)) {
        if (!intlIsUValStr(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("calendar is not a well-formed calendar value");
        }
        setKey("ca", s);
      }
      if (readStr("collation", s)) {
        if (!intlIsUValStr(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("collation is not a well-formed collation value");
        }
        setKey("co", s);
      }
      if (readStr("firstDayOfWeek", s)) {
        if (s.size() == 1 && s[0] >= '0' && s[0] <= '7')
          s = kIntlWeekdays[(s[0] - '0') % 7];
        if (!intlIsUValStr(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("firstDayOfWeek is not a well-formed firstDayOfWeek value");
        }
        setKey("fw", s);
      }
      if (readStr("hourCycle", s)) {
        if (s != "h11" && s != "h12" && s != "h23" && s != "h24") {
          rt->gcTop = gf.prev;
          rt->throwRangeError("Value " + s + " out of range for Intl.Locale options property hourCycle");
        }
        loc.setUKey("hc", s);
      }
      if (readStr("caseFirst", s)) {
        if (s != "upper" && s != "lower" && s != "false") {
          rt->gcTop = gf.prev;
          rt->throwRangeError("Value " + s + " out of range for Intl.Locale options property caseFirst");
        }
        loc.setUKey("kf", s);
      }
      JSVal numV = rt->getProp(optRoot, rt->internProp("numeric"));
      if (numV != JS_UNDEF)
        loc.setUKey("kn", isTruthy(numV) ? "" : "false");
      if (readStr("numberingSystem", s)) {
        if (!intlIsUValStr(s)) {
          rt->gcTop = gf.prev;
          rt->throwRangeError("numberingSystem is not a well-formed numberingSystem value");
        }
        setKey("nu", s);
      }
      rt->gcTop = gf.prev;
      loc.rebuildStrings();
    }
  }
  return makeIntlLocaleObj(rt, std::move(loc));
}

[[gnu::noinline, gnu::cold]] JSVal natIntlLocaleMaximize(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSIntlLocale loc = *requireIntlLocale(rt, th, "maximize");
  intl::maximize(loc);
  loc.rebuildStrings();
  return makeIntlLocaleObj(rt, std::move(loc));
}

[[gnu::noinline, gnu::cold]] JSVal natIntlLocaleMinimize(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSIntlLocale loc = *requireIntlLocale(rt, th, "minimize");
  intl::minimize(loc);
  loc.rebuildStrings();
  return makeIntlLocaleObj(rt, std::move(loc));
}

[[gnu::cold]] IntlChoice intlChooseNew(JSRuntime* rt, JSVal locales) {
  IntlChoice out;
  if (locales != JS_UNDEF)
    for (const std::string& tag : canonicalizeLocaleList(rt, locales)) {
      JSIntlLocale parsed;
      if (!parseBcp47Locale(tag, parsed))
        continue;
      std::string_view name = parsed.baseName;
      out.locale = intl::best_available(name);
      if (name.empty())
        continue;
      out.name = out.tag = name;
      out.keys = std::move(parsed.uKeys);
      return out;
    }
  std::string_view name = "en-US";
  out.locale = intl::best_available(name);
  out.name = out.tag = name;
  return out;
}

// toLocaleString() is called in loops: the choice for the last text is kept, and the formats that were made last
IntlChoice intlChoose(JSRuntime* rt, JSVal locales) {
  thread_local struct {
    std::string given;
    IntlChoice choice;
    bool used = false;
  } last;
  if (locales != JS_UNDEF && !isTag(locales, TAG_STR))
    return intlChooseNew(rt, locales);
  const std::string_view given = locales == JS_UNDEF ? std::string_view() : strView(asPtr<JSString>(locales));
  if (!last.used || last.given != given || (locales != JS_UNDEF && given.empty())) {
    IntlChoice made = intlChooseNew(rt, locales);
    last.given = given;
    last.choice = std::move(made);
    last.used = true;
  }
  return last.choice;
}

// The numbering system: an option goes before the extension of the locale, which is kept only if it is used
size_t intlSystem(JSRuntime* rt, JSVal options, IntlChoice& choice) {
  size_t wanted = intl::kNone;
  const JSVal v = options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp("numberingSystem"));
  if (v != JS_UNDEF) {
    const std::string_view given = strView(asPtr<JSString>(toStrVal(rt, v)));
    if (!intlIsUValStr(given))
      rt->throwRangeError("Invalid numberingSystem : " + std::string(given));
    wanted = intl::find_system(intlToLower(given));
  }
  const std::string* const key = choice.key("nu");
  const size_t own = key ? intl::find_system(*key) : intl::kNone;
  if (own != intl::kNone && (wanted == intl::kNone || wanted == own))
    choice.tag += "-u-nu-" + *key;
  return wanted != intl::kNone ? wanted : own != intl::kNone ? own
                                                             : intl::default_system(choice.locale);
}

// ECMA-402 16.1.3, SetNumberFormatDigitOptions
[[gnu::cold]] void intlReadDigits(JSRuntime* rt, JSVal options, const char* of, intl::Digits& d, int least, int most, bool compact) {
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  d.min_integer = intlNumberOption(rt, get("minimumIntegerDigits"), "minimumIntegerDigits", 1, 21, 1);
  const JSVal minFraction = get("minimumFractionDigits"), maxFraction = get("maximumFractionDigits");
  const JSVal minSignificant = get("minimumSignificantDigits"), maxSignificant = get("maximumSignificantDigits");
  d.increment = (unsigned)intlNumberOption(rt, get("roundingIncrement"), "roundingIncrement", 1, 5000, 1);
  static constexpr unsigned kIncrements[] = {1, 2, 5, 10, 20, 25, 50, 100, 200, 250, 500, 1000, 2000, 2500, 5000};
  if (std::find(std::begin(kIncrements), std::end(kIncrements), d.increment) == std::end(kIncrements))
    rt->throwRangeError("roundingIncrement value is out of range.");
  d.mode = (intl::Rounding)intlNamed(rt, options, of, "roundingMode", intl::kRoundingNames, (size_t)intl::Rounding::HalfExpand);
  const size_t priority = intlNamed(rt, options, of, "roundingPriority", kIntlPriorities, 0);
  d.strip_zeros = intlNamed(rt, options, of, "trailingZeroDisplay", kIntlTrailing, 0) != 0;
  if (d.increment != 1)
    most = least;
  using Type = intl::Digits::Type;
  const bool hasSignificant = minSignificant != JS_UNDEF || maxSignificant != JS_UNDEF, hasFraction = minFraction != JS_UNDEF || maxFraction != JS_UNDEF;
  const bool significant = priority != 0 || hasSignificant, fraction = priority != 0 || (!significant && (hasFraction || !compact));
  if (significant && hasSignificant) {
    d.min_significant = intlNumberOption(rt, minSignificant, "minimumSignificantDigits", 1, 21, 1);
    d.max_significant = intlNumberOption(rt, maxSignificant, "maximumSignificantDigits", d.min_significant, 21, 21);
  }
  if (fraction && hasFraction) {
    const int from = intlNumberOption(rt, minFraction, "minimumFractionDigits", 0, 100, -1);
    const int to = intlNumberOption(rt, maxFraction, "maximumFractionDigits", 0, 100, -1);
    if (from >= 0 && to >= 0 && from > to)
      rt->throwRangeError("maximumFractionDigits value is out of range.");
    d.min_fraction = from >= 0 ? from : std::min(least, to);
    d.max_fraction = to >= 0 ? to : std::max(most, from);
  } else {
    d.min_fraction = least;
    d.max_fraction = most;
  }
  if (!significant && !fraction) {
    d.min_fraction = d.max_fraction = 0;
    d.max_significant = 2;
  }
  d.type = priority == 1 || (!significant && !fraction) ? Type::More : priority == 2 ? Type::Less
                                                                   : hasSignificant  ? Type::Significant
                                                                                     : Type::Fraction;
  if (d.increment != 1) {
    if (d.type != Type::Fraction)
      rt->throwTypeError("roundingIncrement value is invalid.");
    if (d.max_fraction != d.min_fraction)
      rt->throwRangeError("roundingIncrement value is out of range.");
  }
}

// ECMA-402 16.5.16, ToIntlMathematicalValue: strings and BigInts keep all their digits
intl::Decimal intlDecimal(JSRuntime* rt, JSVal v) {
  v = rt->toPrimitive(v, "number");
  if (isBigInt(v)) {
    const VmBigInt big = bigFromVal(v);
    const std::string digits = big.toStr();
    return intl::Decimal(std::string_view(digits).substr(big.neg), big.neg);
  }
  const double d = rt->toNumberVal(v);
  if (!isTag(v, TAG_STR) || !std::isfinite(d) || d == 0.0)
    return intl::Decimal(d);
  std::string_view text = strView(asPtr<JSString>(v));
  const size_t from = text.find_first_of("+-.0123456789"), to = text.find_last_of(".0123456789");
  if (from == text.npos || text.find_first_of("xXoObB") != text.npos)
    return intl::Decimal(d);
  text = text.substr(from, to + 1 - from);
  const bool minus = text[0] == '-';
  if (minus || text[0] == '+')
    text.remove_prefix(1);
  const size_t e = std::min(text.find_first_of("eE"), text.size());
  int exponent = 0;
  if (e < text.size())
    std::from_chars(text.data() + e + (text[e + 1] == '+' ? 2 : 1), text.data() + text.size(), exponent);
  return intl::Decimal(text.substr(0, e), minus, exponent);
}

// `units` are the names, with \0 behind each, for the numbers that parts belong to
JSVal intlPartsArray(JSRuntime* rt, const intl::Parts& parts, bool ofRange, const char* units) {
  static constexpr const char* kSources[] = {"shared", "startRange", "endRange"};
  JSArray* out = rt->newArray(0);
  JSVal root = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  size_t from = 0;
  for (const intl::Parts::Entry& e : parts.list) {
    JSObject* const o = rt->newObject(0, rt->objProto);
    rt->arrAppend(out, fromPtr(TAG_OBJ, o));
    intlSetText(rt, o, "type", intl::kPartNames[(size_t)e.part]);
    intlSetText(rt, o, "value", std::string_view(parts.text).substr(from, e.end - from));
    if (ofRange)
      intlSetText(rt, o, "source", kSources[(size_t)e.source]);
    if (units && e.unit >= 0) {
      const char* name = units;
      for (int i = 0; i < e.unit; i++)
        name += std::strlen(name) + 1;
      intlSetText(rt, o, "unit", name);
    }
    from = e.end;
  }
  rt->gcTop = gf.prev;
  return root;
}

// Reads the options; `unit` is the name of theirs
const intl::NumberFormat& intlNumberFormat(JSRuntime* rt, IntlChoice& choice, JSVal given, std::string& unit) {
  static constexpr const char of[] = "NumberFormat";
  JSVal options = intlOptions(rt, given);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  static constexpr const char *kMatchers[] = {"lookup", "best fit"}, *kSigns[] = {"standard", "accounting"};
  intlNamed(rt, options, of, "localeMatcher", kMatchers, 1);
  OnFrame<intl::NumberOptions> o(rt);
  o.system = intlSystem(rt, options, choice);
  o.style = (intl::Style)intlNamed(rt, options, of, "style", intl::kStyleNames, 0);
  if (const JSVal v = get("currency"); v != JS_UNDEF) {
    const std::string_view code = strView(asPtr<JSString>(toStrVal(rt, v)));
    if (code.size() != 3 || !intlAllAlpha(code))
      rt->throwRangeError("Invalid currency code : " + std::string(code));
    o.currency = intlToUpper(code);
  } else if (o.style == intl::Style::Currency) {
    rt->throwTypeError("Currency code is required with currency style.");
  }
  o.currency_display = (intl::CurrencyDisplay)intlNamed(rt, options, of, "currencyDisplay", intl::kCurrencyDisplayNames, 0);
  o.accounting = intlNamed(rt, options, of, "currencySign", kSigns, 0) != 0;
  if (const JSVal v = get("unit"); v != JS_UNDEF) {
    const std::string_view name = strView(asPtr<JSString>(toStrVal(rt, v)));
    o.unit = intl::find_unit(name);
    if (!o.unit)
      rt->throwRangeError("Invalid unit argument for Intl.NumberFormat() '" + std::string(name) + "'");
    unit = name;
  } else if (o.style == intl::Style::Unit) {
    rt->throwTypeError("Invalid unit argument for Intl.NumberFormat() ''");
  }
  static constexpr const char* kUnitDisplays[] = {"short", "narrow", "long"};
  static constexpr intl::Width kWidths[] = {intl::Width::Short, intl::Width::Narrow, intl::Width::Long};
  o.unit_width = kWidths[intlNamed(rt, options, of, "unitDisplay", kUnitDisplays, 0)];
  o.notation = (intl::Notation)intlNamed(rt, options, of, "notation", intl::kNotationNames, 0);
  const bool compact = o.notation == intl::Notation::Compact, currency = o.style == intl::Style::Currency && o.notation == intl::Notation::Standard;
  const int ofCurrency = currency ? intl::currency_digits(o.currency) : 0;
  intlReadDigits(rt, options, of, o, ofCurrency, currency ? ofCurrency : o.style == intl::Style::Percent ? 0
                                                                                                         : 3,
                 compact);
  static constexpr const char* kCompactDisplays[] = {"short", "long"};
  o.compact_width = intlNamed(rt, options, of, "compactDisplay", kCompactDisplays, 0) ? intl::Width::Long : intl::Width::Short;
  const intl::Grouping usual = compact ? intl::Grouping::Min2 : intl::Grouping::Auto;
  const JSVal grouping = get("useGrouping");
  if (grouping == JS_TRUE) {
    o.grouping = intl::Grouping::Always;
  } else if (grouping != JS_UNDEF && !isTruthy(grouping)) {
    o.grouping = intl::Grouping::Never;
  } else {
    static constexpr const char* kGroupings[] = {"min2", "auto", "always", "true", "false"};
    const intl::Grouping values[] = {intl::Grouping::Min2, intl::Grouping::Auto, intl::Grouping::Always, usual, usual};
    size_t i = countof(kGroupings) - 1;
    if (grouping != JS_UNDEF) {
      const JSVal text = toStrVal(rt, grouping);
      for (i = 0; i < countof(kGroupings) && strView(asPtr<JSString>(text)) != kGroupings[i];)
        i++;
      if (i == countof(kGroupings))
        rt->throwRangeError("Value " + std::string(strView(asPtr<JSString>(text))) + " out of range for Intl.NumberFormat options property useGrouping");
    }
    o.grouping = values[i];
  }
  o.sign = (intl::Sign)intlNamed(rt, options, of, "signDisplay", intl::kSignNames, 0);
  rt->gcTop = gf.prev;
  return intlKnownFormat(choice, o);
}

[[gnu::noinline, gnu::cold]] JSVal natIntlNumResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* nf = intlThisNumber(rt, intlUnwrap<JSIntlNumFmt, NK_INTL_NUM>(rt, th, rt->intlNumProto), "resolvedOptions");
  const intl::NumberOptions& f = nf->format;
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", nf->locale);
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[f.system].name);
  intlSetText(rt, o, "style", intl::kStyleNames[(size_t)f.style]);
  if (f.style == intl::Style::Currency) {
    intlSetText(rt, o, "currency", f.currency);
    intlSetText(rt, o, "currencyDisplay", intl::kCurrencyDisplayNames[(size_t)f.currency_display]);
    intlSetText(rt, o, "currencySign", f.accounting ? "accounting" : "standard");
  } else if (f.style == intl::Style::Unit) {
    intlSetText(rt, o, "unit", nf->unit);
    intlSetText(rt, o, "unitDisplay", intl::kWidthNames[(size_t)f.unit_width]);
  }
  intlSetDigits(rt, o, f);
  if (f.grouping == intl::Grouping::Never)
    createDataProp(*rt, o, rt->internProp("useGrouping"), JS_FALSE);
  else
    intlSetText(rt, o, "useGrouping", intl::kGroupingNames[(size_t)f.grouping]);
  intlSetText(rt, o, "notation", intl::kNotationNames[(size_t)f.notation]);
  if (f.notation == intl::Notation::Compact)
    intlSetText(rt, o, "compactDisplay", intl::kWidthNames[(size_t)f.compact_width]);
  intlSetText(rt, o, "signDisplay", intl::kSignNames[(size_t)f.sign]);
  intlSetRounding(rt, o, f);
  return fromPtr(TAG_OBJ, o);
}

JSVal intlChain(JSRuntime* rt, JSVal th, JSObject* proto, JSVal made) {
  if (!intlInherits(rt, th, proto))
    return made;
  JSVal roots[2] = {th, made};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  PropDesc d;
  d.v[PropDesc::kValue] = made;
  d.hasVal = d.hasW = d.hasEnum = d.hasConf = true;
  definePropertyAs(rt, th, rt->propKeyToVal(intlFallbackKey(rt)), d, true);
  rt->gcTop = gf.prev;
  return th;
}

[[gnu::noinline, gnu::cold]] JSVal natIntlNumFmtCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  OnFrame<std::string> unit(rt);
  const intl::NumberFormat& format = intlNumberFormat(rt, choice, n > 1 ? a[1] : JS_UNDEF, unit);
  JSIntlNumFmt nf{std::move(choice.tag), std::move(unit), format};
  JSObject* o = rt->newObject(0, rt->intlNumProto);
  attachNative<JSIntlNumFmt, NK_INTL_NUM>(o, std::move(nf));
  return intlChain(rt, th, rt->intlNumProto, fromPtr(TAG_OBJ, o));
}

// --- Intl.PluralRules ---

JSVal natIntlPluralResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* pr = intlThisPlural(rt, th, "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal root = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  intlSetText(rt, o, "locale", pr->locale);
  intlSetText(rt, o, "type", pr->ordinal ? "ordinal" : "cardinal");
  const intl::NumberOptions& f = pr->format.options();
  intlSetText(rt, o, "notation", intl::kNotationNames[(size_t)f.notation]);
  if (f.notation == intl::Notation::Compact)
    intlSetText(rt, o, "compactDisplay", intl::kWidthNames[(size_t)f.compact_width]);
  intlSetDigits(rt, o, pr->format);
  JSArray* const names = rt->newArray(0);
  createDataProp(*rt, o, rt->internProp("pluralCategories"), fromPtr(TAG_ARR, names));
  const auto has = [&](std::string_view name) {
    for (std::string_view rules = pr->rules; !rules.empty();) {
      if (rules.substr(0, rules.find(':')) == name)
        return true;
      const size_t end = rules.find(';');
      rules = end == rules.npos ? std::string_view() : rules.substr(end + 1);
    }
    return name == "other";
  };
  for (const std::string_view name : intl::kPluralNames)
    if (has(name))
      rt->arrAppend(names, fromPtr(TAG_STR, rt->newString(name)));
  intlSetRounding(rt, o, pr->format);
  rt->gcTop = gf.prev;
  return root;
}

[[gnu::noinline, gnu::cold]] JSVal natIntlPluralCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char *of = "PluralRules", *kTypes[] = {"cardinal", "ordinal"}, *kMatchers[] = {"lookup", "best fit"}, *kDisplays[] = {"short", "long"};
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  JSVal options = intlOptions(rt, n > 1 ? a[1] : JS_UNDEF);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  intlNamed(rt, options, of, "localeMatcher", kMatchers, 1);
  OnFrame<JSIntlPluralRules> pr(rt);
  pr.ordinal = intlNamed(rt, options, of, "type", kTypes, 0) != 0;
  OnFrame<intl::NumberOptions> o(rt);
  o.notation = (intl::Notation)intlNamed(rt, options, of, "notation", intl::kNotationNames, 0);
  const size_t display = intlNamed(rt, options, of, "compactDisplay", kDisplays, 0);
  o.compact_width = display ? intl::Width::Long : intl::Width::Short;
  intlReadDigits(rt, options, of, o, 0, 3, o.notation == intl::Notation::Compact);
  pr.format = intl::NumberFormat(choice.name, choice.locale, o);
  pr.rules = pr.ordinal ? intl::ordinal_rules(choice.name) : intl::cardinal_rules(choice.name);
  pr.locale = std::move(choice.tag);
  pr.name = std::move(choice.name);
  rt->gcTop = gf.prev;
  JSObject* made = rt->newObject(0, rt->intlPlurProto);
  attachNative<JSIntlPluralRules, NK_INTL_PLUR>(made, std::move(pr));
  return fromPtr(TAG_OBJ, made);
}

// ECMA-402 9.2.7, FilterLocales: those that there is data for, or for what they end in
[[gnu::cold]] JSVal natIntlSupportedLocalesOf(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char* kMatchers[] = {"lookup", "best fit"};
  OnFrame<std::vector<std::string>> list(rt, canonicalizeLocaleList(rt, n > 0 ? a[0] : JS_UNDEF));
  intlNamed(rt, intlOptions(rt, n > 1 ? a[1] : JS_UNDEF), "supportedLocalesOf", "localeMatcher", kMatchers, 1);
  list.erase(std::remove_if(list.begin(), list.end(), [](const std::string& tag) {
               JSIntlLocale parsed;
               std::string_view name;
               if (parseBcp47Locale(tag, parsed))
                 name = parsed.baseName, intl::best_available(name);
               return name.empty();
             }),
             list.end());
  return intlTextArray(rt, list);
}

// ECMA-402 11.1.2, CreateDateTimeFormat; `all` for toLocaleString(), which shows date and time
[[gnu::cold]] JSIntlDateFmt intlDateFormat(JSRuntime* rt, JSVal locales, JSVal given, IntlDateKind required, bool all, const temporal::Zone* zone) {
  static constexpr const char of[] = "DateTimeFormat";
  using W = intl::DateWidth;
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, locales));
  JSVal options = intlOptions(rt, given);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  static constexpr const char *kMatchers[] = {"lookup", "best fit"}, *kFormats[] = {"basic", "best fit"}, *kCycles[] = {"", "h11", "h12", "h23", "h24"};
  static constexpr char kLetters[] = {0, 'K', 'h', 'H', 'k'};
  intlNamed(rt, options, of, "localeMatcher", kMatchers, 1);
  intl::DateOptions o;
  bool calendar = false;
  if (const JSVal v = get("calendar"); v != JS_UNDEF) {
    const std::string_view name = strView(asPtr<JSString>(toStrVal(rt, v)));
    if (!intlIsUValStr(name))
      rt->throwRangeError("Invalid calendar : " + std::string(name));
    calendar = intlCalendar(name, o.calendar);
  }
  o.system = intlSystem(rt, options, choice);
  const JSVal hour12 = get("hour12");
  o.hour_letter = kLetters[intlNamed(rt, options, of, "hourCycle", kCycles, 0)];
  const char usual = intl::default_hour(choice.name);
  if (hour12 != JS_UNDEF) {
    const bool short12 = usual == 'h' || usual == 'K', japan = choice.name == "ja" || (choice.name.size() > 3 && choice.name.compare(choice.name.size() - 3, 3, "-JP") == 0);
    o.hour_letter = !isTruthy(hour12) ? (short12 ? 'H' : usual) : short12 ? usual
                                                              : japan     ? 'K'
                                                                          : 'h';
  } else if (const std::string* const key = choice.key("hc")) {
    for (size_t i = 1; i < countof(kCycles); i++)
      if (*key == kCycles[i] && (!o.hour_letter || o.hour_letter == kLetters[i])) {
        o.hour_letter = kLetters[i];
        intlKeepKey(choice, "hc", *key);
      }
  }
  const std::string* const key = choice.key("ca");
  if (intl::Calendar own; key && intlCalendar(*key, own) && (!calendar || own == o.calendar)) {
    o.calendar = own;
    intlKeepKey(choice, "ca", std::string(intl::calendar_name(own)));
  } else if (!calendar) {
    o.calendar = intl::default_calendar(choice.name);
  }
  if (!o.hour_letter)
    o.hour_letter = usual;
  OnFrame<JSIntlDateFmt> out(rt);
  if (const JSVal v = get("timeZone"); v != JS_UNDEF || zone) {
    if (v != JS_UNDEF && zone)
      rt->throwTypeError("Invalid option : timeZone");
    const OnFrame<std::string> name(rt, zone ? temporal::zoneName(*zone) : std::string(strView(asPtr<JSString>(toStrVal(rt, v)))));
    out.zone = VmTimeZone::find(name);
    if (!out.zone)
      rt->throwRangeError("Invalid time zone specified: " + name);
    out.timeZone = out.zone->name;
  } else {
    out.timeZone = VmTimeZone::systemName(localZoneOffset(nowUtcMs()).seconds);
  }
  const char* field = nullptr;  // the first one that is given
  const auto width = [&](const char* name, std::initializer_list<W> allowed) {
    const W w = intlDateWidth(rt, options, name, allowed);
    if (w != W::None && !field)
      field = name;
    return w;
  };
  o.weekday = width("weekday", {W::Narrow, W::Short, W::Long});
  o.era = width("era", {W::Narrow, W::Short, W::Long});
  o.year = width("year", {W::TwoDigit, W::Numeric});
  o.month = width("month", {W::TwoDigit, W::Numeric, W::Narrow, W::Short, W::Long});
  o.day = width("day", {W::TwoDigit, W::Numeric});
  o.day_period = width("dayPeriod", {W::Narrow, W::Short, W::Long});
  o.hour = width("hour", {W::TwoDigit, W::Numeric});
  o.minute = width("minute", {W::TwoDigit, W::Numeric});
  o.second = width("second", {W::TwoDigit, W::Numeric});
  o.fraction = intlNumberOption(rt, get("fractionalSecondDigits"), "fractionalSecondDigits", 1, 3, 0);
  if (o.fraction && !field)
    field = "fractionalSecondDigits";
  o.zone = (intl::ZoneWidth)intlNamed(rt, options, of, "timeZoneName", intl::kZoneWidthNames, 0);
  if (o.zone != intl::ZoneWidth::None && !field)
    field = "timeZoneName";
  intlNamed(rt, options, of, "formatMatcher", kFormats, 1);
  o.date_style = (intl::DateStyle)intlNamed(rt, options, of, "dateStyle", intl::kDateStyleNames, (size_t)intl::DateStyle::None);
  o.time_style = (intl::DateStyle)intlNamed(rt, options, of, "timeStyle", intl::kDateStyleNames, (size_t)intl::DateStyle::None);
  rt->gcTop = gf.prev;
  out.given = o;
  const bool dateStyle = o.date_style != intl::DateStyle::None, timeStyle = o.time_style != intl::DateStyle::None;
  if (dateStyle || timeStyle) {
    if (field)
      rt->throwTypeError(std::string("Can't set option ") + field + " when " + (dateStyle ? "dateStyle" : "timeStyle") + " is used");
    if (dateStyle ? required == IntlDateKind::Time : required == IntlDateKind::Date)
      rt->throwTypeError(std::string("Invalid option : ") + (dateStyle ? "dateStyle" : "timeStyle"));
    if (timeStyle && required == IntlDateKind::Date)
      rt->throwTypeError("Invalid option : timeStyle");
  } else if (!(required != IntlDateKind::Time && o.has_date()) && !(required != IntlDateKind::Date && o.has_time())) {
    if (required != IntlDateKind::Time)
      o.year = o.month = o.day = W::Numeric;
    if (required == IntlDateKind::Time || all)
      o.hour = o.minute = o.second = W::Numeric;
  }
  out.format = intlKnownDateFormat(choice, o);
  if (zone || o.zone != intl::ZoneWidth::None || o.time_style <= intl::DateStyle::Long)
    out.names = intl::ZoneNames(choice.name, choice.locale, o.system, out.timeZone == "+00:00" ? "Etc/GMT" : out.timeZone);
  out.locale = std::move(choice.tag);
  out.name = std::move(choice.name);
  out.data = choice.locale;
  out.zoned = zone;
  return out;
}

// GetDateTimeFormat and AdjustDateTimeStyleFormat; false if the options are all for something else
static bool intlTemporalOptions(const JSIntlDateFmt& f, TemporalKind kind, intl::DateOptions& o) {
  using W = intl::DateWidth;
  using Kind = TemporalKind;
  using Style = intl::DateStyle;
  const intl::DateOptions& given = f.given;
  const bool months = kind == Kind::PlainYearMonth || kind == Kind::PlainMonthDay;
  const bool dates = kind != Kind::PlainTime, times = kind == Kind::PlainTime || kind == Kind::PlainDateTime;
  o = given;
  if (given.date_style != Style::None || given.time_style != Style::None) {
    if (kind == Kind::Instant)
      return true;
    // A style without the name of the zone
    o.time_style = times && given.time_style != Style::None ? std::max(given.time_style, Style::Medium) : Style::None;
    if (!dates)
      o.date_style = Style::None;
    if (months && o.date_style != Style::None) {
      const intl::DateFields has = intl::DateFormat(f.name, f.data, o).fields();
      static_cast<intl::DateFields&>(o) = {};
      o.date_style = Style::None;
      o.month = has.month;
      if (kind == Kind::PlainMonthDay)
        o.day = has.day;
      else
        o.era = has.era, o.year = has.year;
      return true;
    }
    return o.date_style != Style::None || o.time_style != Style::None;
  }
  const bool any = given.has_date() || given.has_time();
  if (kind != Kind::Instant) {
    static_cast<intl::DateFields&>(o) = {};
    if (dates) {
      if (!months)
        o.weekday = given.weekday;
      if (kind != Kind::PlainMonthDay)
        o.era = given.era, o.year = given.year;
      o.month = given.month;
      if (kind != Kind::PlainYearMonth)
        o.day = given.day;
    }
    if (times)
      o.day_period = given.day_period, o.hour = given.hour, o.minute = given.minute, o.second = given.second, o.fraction = given.fraction;
  }
  if (o.has_date() || o.has_time())
    return true;
  if (any)
    return false;
  if (dates)
    o.month = W::Numeric;
  if (dates && kind != Kind::PlainMonthDay)
    o.year = W::Numeric;
  if (dates && kind != Kind::PlainYearMonth)
    o.day = W::Numeric;
  if (times || kind == Kind::Instant)
    o.hour = o.minute = o.second = W::Numeric;
  if (f.zoned && o.zone == intl::ZoneWidth::None)
    o.zone = intl::ZoneWidth::Short;
  return true;
}

IntlDateValue intlDateValue(JSRuntime* rt, const JSVal* a, u32 n) {
  IntlDateValue v;
  if (n == 0 || a[0] == JS_UNDEF)
    v.ms = nowUtcMs();
  else if (const JSTemporal* const t = asTemporal(a[0]); t && t->kind != TemporalKind::Duration)
    v.temporal = t;
  else if (const auto* d = asNativeVal<JSDate, NK_DATE>(a[0]))
    v.ms = d->ms;
  else
    v.ms = rt->toNumberVal(a[0]);
  return v;
}

void intlHandleDate(JSRuntime* rt, const JSIntlDateFmt& f, IntlDateValue& v) {
  if (!v.temporal) {
    if (!std::isfinite(v.ms) || std::fabs(v.ms) > 8.64e15)
      rt->throwRangeError("Invalid time value");
    v.ms = std::trunc(v.ms);
    v.format = &f.format;
    return;
  }
  const JSTemporal& t = *v.temporal;
  const TemporalKind kind = t.kind;
  if (kind == TemporalKind::ZonedDateTime)
    rt->throwTypeError("Intl.DateTimeFormat does not format a Temporal.ZonedDateTime, use its toLocaleString()");
  const bool months = kind == TemporalKind::PlainYearMonth || kind == TemporalKind::PlainMonthDay;
  if (kind != TemporalKind::Instant && kind != TemporalKind::PlainTime && t.calendar != f.given.calendar && (months || t.calendar != intl::Calendar::Iso))
    rt->throwRangeError("The calendar is not that of the Intl.DateTimeFormat");
  v.plain = kind != TemporalKind::Instant;
  temporal::DateTime at = t.iso;
  if (kind == TemporalKind::PlainTime)
    at.date = {1970, 1, 1};
  else if (kind != TemporalKind::PlainDateTime)
    at.time = {{12}};
  v.ms = (double)(int64_t)temporal::floorDiv(v.plain ? temporal::utcOf(at) : t.ns, 1000000);
  for (const auto& [of, format] : f.temporal)
    if (of == kind) {
      v.format = &format;
      return;
    }
  intl::DateOptions o;
  if (!intlTemporalOptions(f, kind, o))
    rt->throwTypeError("The options of the Intl.DateTimeFormat have no field of the Temporal object");
  v.format = &f.temporal.emplace_back(kind, intl::DateFormat(f.name, f.data, o)).second;
}

intl::DateFormat::ZoneText intlMoment(const JSIntlDateFmt& f, const IntlDateValue& v, intl::Moment& m) {
  const double ms = v.ms;
  const int seconds = v.plain ? 0 : f.zone ? f.zone->at((int64_t)std::floor(ms / 1000.0)).seconds : localZoneOffset(ms).seconds;
  const DateParts p = utcPartsFromMs(ms + seconds * 1000.0);
  m.year = p.year;
  m.month = p.month;
  m.day = p.day;
  m.weekday = p.wday;
  m.hour = p.hour;
  m.minute = p.min;
  m.second = p.sec;
  m.millisecond = p.ms;
  return [&f, ms](char letter, size_t size) { return f.names.text((int64_t)std::floor(ms / 1000.0), letter, size, intlZoneClock(f.zone.get(), f.timeZone)); };
}

[[gnu::noinline, gnu::cold]] JSVal natIntlDtResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* f = intlThisDate(rt, intlUnwrap<JSIntlDateFmt, NK_INTL_DT>(rt, th, rt->intlDtProto), "resolvedOptions");
  JSObject* const o = rt->newObject(0, rt->objProto);
  JSVal root = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  const intl::DateOptions& options = f->format.options();
  const bool styles = options.date_style != intl::DateStyle::None || options.time_style != intl::DateStyle::None;
  const intl::DateFields has = f->format.fields();
  const auto put = [&](const char* name, intl::DateWidth w) {
    if (!styles && w != intl::DateWidth::None)
      intlSetText(rt, o, name, intl::kDateWidthNames[(size_t)w]);
  };
  intlSetText(rt, o, "locale", f->locale);
  intlSetText(rt, o, "calendar", intl::calendar_name(options.calendar));
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[options.system].name);
  intlSetText(rt, o, "timeZone", f->timeZone);
  if (has.hour != intl::DateWidth::None) {
    const char letter = f->format.hour_letter();
    intlSetText(rt, o, "hourCycle", letter == 'K' ? "h11" : letter == 'h' ? "h12"
                                                        : letter == 'H'   ? "h23"
                                                                          : "h24");
    createDataProp(*rt, o, rt->internProp("hour12"), letter == 'K' || letter == 'h' ? JS_TRUE : JS_FALSE);
  }
  put("weekday", has.weekday);
  put("era", has.era);
  put("year", has.year);
  put("month", has.month);
  put("day", has.day);
  put("dayPeriod", has.day_period);
  put("hour", has.hour);
  put("minute", has.minute);
  put("second", has.second);
  if (!styles && has.fraction)
    createDataProp(*rt, o, rt->internProp("fractionalSecondDigits"), fromNum(has.fraction));
  if (!styles && has.zone != intl::ZoneWidth::None)
    intlSetText(rt, o, "timeZoneName", intl::kZoneWidthNames[(size_t)has.zone]);
  if (options.date_style != intl::DateStyle::None)
    intlSetText(rt, o, "dateStyle", intl::kDateStyleNames[(size_t)options.date_style]);
  if (options.time_style != intl::DateStyle::None)
    intlSetText(rt, o, "timeStyle", intl::kDateStyleNames[(size_t)options.time_style]);
  rt->gcTop = gf.prev;
  return root;
}

[[gnu::noinline, gnu::cold]] JSVal natIntlDtFmtCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSIntlDateFmt f = intlDateFormat(rt, n > 0 ? a[0] : JS_UNDEF, n > 1 ? a[1] : JS_UNDEF, IntlDateKind::Any, false);
  JSObject* o = rt->newObject(0, rt->intlDtProto);
  attachNative<JSIntlDateFmt, NK_INTL_DT>(o, std::move(f));
  return intlChain(rt, th, rt->intlDtProto, fromPtr(TAG_OBJ, o));
}

// --- Intl.ListFormat ---

[[gnu::noinline, gnu::cold]] JSVal natIntlListCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "ListFormat";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  const JSVal options = intlOptionsObject(rt, n > 1 ? a[1] : JS_UNDEF);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const auto type = (intl::ListType)intlNamed(rt, options, of, "type", intl::kListTypeNames, 0);
  const auto width = (intl::Width)intlNamed(rt, options, of, "style", intl::kWidthNames, 0);
  return intlObject<JSIntlListFmt, NK_INTL_LIST>(rt, rt->intlListProto, {choice.name, type, width, intl::ListFormat(choice.name, choice.locale, type, width)});
}

intl::Parts intlListText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts) {
  const auto* const lf = intlThis<JSIntlListFmt, NK_INTL_LIST>(rt, th, "ListFormat", name);
  intl::Parts out(parts);
  if (n == 0 || a[0] == JS_UNDEF)
    return out;
  OnFrame<std::vector<std::string>> items(rt);
  forEachItem(rt, a[0], [&](JSVal v) {
    if (!isTag(v, TAG_STR))
      rt->throwTypeError("Iterable yielded a non-String value");
    items.push_back(rt->toText(v));
  });
  const auto text = [&](size_t i) { return std::string_view(items[i]); };
  lf->format.format(
      items.size(), text, [&](size_t i) { out.add(intl::Part::Element, text(i)); }, [&](std::string_view t) { out.add(intl::Part::Literal, t); });
  return out;
}

// --- Intl.RelativeTimeFormat ---

[[gnu::noinline, gnu::cold]] JSVal natIntlRtfCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "RelativeTimeFormat";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  JSVal options = intlOptions(rt, n > 1 ? a[1] : JS_UNDEF);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const size_t system = intlSystem(rt, options, choice);
  const auto width = (intl::Width)intlNamed(rt, options, of, "style", intl::kWidthNames, 0);
  const bool words = intlNamed(rt, options, of, "numeric", kIntlNumeric, 0) != 0;
  rt->gcTop = gf.prev;
  intl::RelativeFormat format(choice.name, choice.locale, width, words, system);
  return intlObject<JSIntlRelTimeFmt, NK_INTL_RTF>(rt, rt->intlRtfProto, {std::move(choice.tag), std::move(format)});
}

intl::Parts intlRelativeText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts) {
  const auto* const rtf = intlThis<JSIntlRelTimeFmt, NK_INTL_RTF>(rt, th, "RelativeTimeFormat", name);
  const double value = n > 0 ? rt->toNumberVal(a[0]) : std::nan("");
  const JSVal given = toStrVal(rt, n > 1 ? a[1] : JS_UNDEF);
  const std::string_view unit = strView(asPtr<JSString>(given));
  if (!std::isfinite(value))
    rt->throwRangeError("Invalid time value");
  const size_t found = intl::find_relative_unit(unit);
  if (found == intl::kNone)
    rt->throwRangeError("Invalid unit argument for " + std::string(name) + "() '" + std::string(unit) + "'");
  intl::Parts out(parts);
  rtf->format.format(value, found, out);
  return out;
}

// --- Intl.DisplayNames ---

[[gnu::noinline, gnu::cold]] JSVal natIntlDispCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "DisplayNames";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  if (n < 2 || a[1] == JS_UNDEF)
    rt->throwTypeError("Cannot convert undefined or null to object");
  const JSVal options = intlOptionsObject(rt, a[1]);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const auto width = (intl::Width)intlNamed(rt, options, of, "style", intl::kWidthNames, 0);
  const size_t type = intlNamed(rt, options, of, "type", intl::kNameTypeNames, intl::kNone);
  if (type == intl::kNone)
    rt->throwTypeError("Required option \"type\" must not be undefined");
  const bool code = intlNamed(rt, options, of, "fallback", kIntlFallbacks, 0) == 0;
  const bool dialects = intlNamed(rt, options, of, "languageDisplay", kIntlDialects, 0) == 0;
  return intlObject<JSIntlDisplayNames, NK_INTL_DISP>(rt, rt->intlDispProto, {choice.name, intl::DisplayNames(choice.locale, (intl::NameType)type, width, dialects), code});
}

// ECMA-402 12.5.1, CanonicalCodeForDisplayNames; false if it is none
bool intlCanonicalCode(intl::NameType type, std::string& code) {
  const auto all = [&](auto&& wanted) { return std::all_of(code.begin(), code.end(), wanted); };
  const auto letter = [](char c) { return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z'); };
  const auto digit = [](char c) { return c >= '0' && c <= '9'; };
  const auto upper = [&] {
    for (char& c : code)
      if (c >= 'a' && c <= 'z')
        c = (char)(c - 32);
  };
  switch (type) {
  case intl::NameType::Language: {
    JSIntlLocale parsed;
    if (!parseBcp47Locale(code, parsed) || parsed.tag != parsed.baseName)
      return false;
    code = parsed.baseName;
    return true;
  }
  case intl::NameType::Region:
    if (!(code.size() == 2 && all(letter)) && !(code.size() == 3 && all(digit)))
      return false;
    upper();
    return true;
  case intl::NameType::Script:
    if (code.size() != 4 || !all(letter))
      return false;
    code = intlToLower(code);
    code[0] = (char)(code[0] - 32);
    return true;
  case intl::NameType::Currency:
    if (code.size() != 3 || !all(letter))
      return false;
    upper();
    return true;
  case intl::NameType::Calendar:
    if (!intlIsUValStr(code))
      return false;
    code = intl::canonical_value("ca", intlToLower(code));
    return true;
  case intl::NameType::DateTimeField:
    return intl::each_text(intl::data::kDateFields, [&](size_t, std::string_view name) { return name == code; });
  }
  return false;
}

// --- Intl.DurationFormat ---

[[gnu::noinline, gnu::cold]] JSVal natIntlDurCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "DurationFormat";
  using S = intl::DurationOptions::Style;
  enum : size_t { Long,
                  Short,
                  Narrow,
                  Digital };
  enum : size_t { Hours = 4,
                  Minutes,
                  Seconds,
                  Milliseconds,
                  Microseconds,
                  Nanoseconds };
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  const JSVal options = intlOptionsObject(rt, n > 1 ? a[1] : JS_UNDEF);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  intl::DurationOptions o;
  o.system = intlSystem(rt, options, choice);
  const size_t base = intlNamed(rt, options, of, "style", kIntlDurationStyles, Short);
  const auto numeric = [](S s) { return s == S::Numeric || s == S::TwoDigit; };
  S last = S::Long;
  bool any = false;  // whether there is a last one
  for (size_t i = 0; i < intl::kDurationUnits; i++) {
    const OnFrame<std::string> name(rt, std::string(intl::kDurationUnitNames[i]) + "s");
    const size_t given = intlNamed(rt, options, of, name.c_str(), kIntlUnitStyles, intl::kNone);
    if (given != intl::kNone && (i < Hours ? given > Narrow : i > Seconds && (S)given == S::TwoDigit))
      rt->throwRangeError("Value " + std::string(kIntlUnitStyles[given]) + " out of range for Intl.DurationFormat options property " + name);
    bool always = given != intl::kNone;
    S style = (S)given;
    if (given == intl::kNone && base == Digital) {
      style = i < Hours ? S::Short : S::Numeric;
      always = i >= Hours && i <= Seconds;
    } else if (given == intl::kNone) {
      const bool follows = any && (numeric(last) || last == S::Fractional);
      style = follows ? S::Numeric : (S)base;
      always = follows && (i == Minutes || i == Seconds);
    }
    if (style == S::Numeric && i >= Milliseconds) {
      style = S::Fractional;
      always = false;
    }
    always = intlNamed(rt, options, of, (name + "Display").c_str(), kIntlDisplays, always) != 0;
    if ((always && style == S::Fractional) || (any && last == S::Fractional && style != S::Fractional) ||
        (any && numeric(last) && !numeric(style) && style != S::Fractional))
      rt->throwRangeError("Invalid option : " + name);
    if ((i == Minutes || i == Seconds) && any && numeric(last))
      style = S::TwoDigit;
    o.units[i] = {style, always};
    if (i >= Hours && i <= Microseconds) {
      last = style;
      any = true;
    }
  }
  o.fraction_digits = intlNumberOption(rt, options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp("fractionalDigits")), "fractionalDigits", 0, 9, -1);
  intl::DurationFormat format(choice.name, choice.locale, o, base == Digital ? intl::Width::Short : (intl::Width)base);
  return intlObject<JSIntlDurationFmt, NK_INTL_DUR>(rt, rt->intlDurProto, {std::move(choice.tag), base, std::move(format)});
}

// ECMA-402 13.5.3, ToDurationRecord
intl::Duration intlDuration(JSRuntime* rt, JSVal v) {
  intl::Duration out = {};
  if (const JSTemporal* const t = asTemporal(v, TemporalKind::Duration))
    return t->duration;
  if (isTag(v, TAG_STR)) {
    const std::string_view text = strView(asPtr<JSString>(v));
    if (!intl::parse_duration(text, out))
      rt->throwRangeError("Invalid time value");
    return out;
  }
  if (!isObjectLike(v))
    rt->throwTypeError("Invalid duration");
  static constexpr uint8_t kOrder[] = {3, 4, 8, 7, 5, 1, 9, 6, 2, 0};  // that of the alphabet
  bool any = false;
  for (const size_t i : kOrder) {
    const JSVal field = rt->getProp(v, rt->internProp(std::string(intl::kDurationUnitNames[i]) + "s"));
    if (field == JS_UNDEF)
      continue;
    any = true;
    out[i] = rt->toNumberVal(field);
    if (!std::isfinite(out[i]) || std::trunc(out[i]) != out[i])
      rt->throwRangeError("Invalid time value");
  }
  if (!any)
    rt->throwTypeError("Invalid duration");
  if (!intl::is_valid(out))
    rt->throwRangeError("Invalid time value");
  return out;
}

[[gnu::cold]] JSVal natIntlDurResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const df = intlThis<JSIntlDurationFmt, NK_INTL_DUR>(rt, th, "DurationFormat", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", df->locale);
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[df->format.system].name);
  intlSetText(rt, o, "style", kIntlDurationStyles[df->style]);
  for (size_t i = 0; i < intl::kDurationUnits; i++) {
    const auto& unit = df->format.units[i];
    const std::string name = std::string(intl::kDurationUnitNames[i]) + "s";
    intlSetText(rt, o, name.c_str(), unit.style == intl::DurationOptions::Style::Fractional ? "numeric" : kIntlUnitStyles[(size_t)unit.style]);
    intlSetText(rt, o, (name + "Display").c_str(), kIntlDisplays[unit.always]);
  }
  if (df->format.fraction_digits >= 0)
    rt->setObjProp(o, rt->internProp("fractionalDigits"), fromNum(df->format.fraction_digits));
  return fromPtr(TAG_OBJ, o);
}

[[gnu::noinline, gnu::cold]] JSVal natIntlSegCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  static constexpr const char of[] = "Segmenter";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, n > 0 ? a[0] : JS_UNDEF));
  const JSVal options = intlOptionsObject(rt, n > 1 ? a[1] : JS_UNDEF);
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);
  const auto what = (JSIntlSegmenter::What)intlNamed(rt, options, of, "granularity", kIntlGranularities, 0);
  return intlObject<JSIntlSegmenter, NK_INTL_SEG>(rt, rt->intlSegProto, {choice.name, what});
}

// The segment that begins where the last one ended; false at the end of the text
bool intlNextSegment(JSIntlSegments& s) {
  const std::string_view text = strView(asPtr<JSString>(s.text));
  if (s.to >= text.size())
    return false;
  s.from = s.to;
  s.unit = s.unitBehind;
  if (s.what == JSIntlSegmenter::Words) {
    const utf8::Word word = utf8::next_word(text.data(), text.size(), s.from);
    s.to = word.to;
    s.letters = word.letters;
  } else {
    s.to = s.what == JSIntlSegmenter::Characters ? utf8::next_grapheme(text.data(), text.size(), s.from)
                                                 : utf8::next_sentence(text.data(), text.size(), s.from);
  }
  s.unitBehind += utf8::units(text.data() + s.from, s.to - s.from);
  return true;
}

// ECMA-402 19.7.1, CreateSegmentDataObject
JSVal intlSegmentData(JSRuntime* rt, const JSIntlSegments& s) {
  JSVal roots[2] = {JS_UNDEF, s.text};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSObject* const o = rt->newObject(0, rt->objProto);
  roots[0] = fromPtr(TAG_OBJ, o);
  intlSetText(rt, o, "segment", strView(asPtr<JSString>(s.text)).substr(s.from, s.to - s.from));
  rt->setObjProp(o, rt->internProp("index"), fromNum((double)s.unit));
  rt->setObjProp(o, rt->internProp("input"), s.text);
  if (s.what == JSIntlSegmenter::Words)
    rt->setObjProp(o, rt->internProp("isWordLike"), s.letters ? JS_TRUE : JS_FALSE);
  rt->gcTop = gf.prev;
  return roots[0];
}

[[gnu::cold]] JSVal natIntlLocaleGetWeekInfo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlLocale& loc = *requireIntlLocale(rt, th, "getWeekInfo");
  const std::string_view week = intlPlaceOf(loc).week();
  int first = week[0] - '0';
  if (const std::string* own = loc.findUKey("fw"))
    for (int day = 0; day < 7; day++)
      if (*own == kIntlWeekdays[day])
        first = day ? day : 7;
  JSVal root = fromPtr(TAG_OBJ, rt->newObject(0, rt->objProto));
  GcFrame gf{rt->gcTop, &root, 1};
  rt->gcTop = &gf;
  rt->setObjProp(asPtr<JSObject>(root), rt->internProp("firstDay"), fromNum(first));
  JSArray* const weekend = rt->newArray(0);
  rt->setObjProp(asPtr<JSObject>(root), rt->internProp("weekend"), fromPtr(TAG_ARR, weekend));
  for (const char day : week.substr(1))
    rt->arrAppend(weekend, fromNum(day - '0'));
  rt->gcTop = gf.prev;
  return root;
}

// ECMA-402 10.1.2, InitializeCollator
[[gnu::cold]] JSIntlCollator intlCollator(JSRuntime* rt, JSVal locales, JSVal given) {
  static constexpr const char of[] = "Collator";
  OnFrame<IntlChoice> choice(rt, intlChoose(rt, locales));
  JSVal options = intlOptions(rt, given);
  GcFrame gf{rt->gcTop, &options, 1};
  rt->gcTop = &gf;
  const auto get = [&](const char* name) { return options == JS_UNDEF ? JS_UNDEF : rt->getProp(options, rt->internProp(name)); };
  OnFrame<JSIntlCollator> out(rt);
  out.search = intlNamed(rt, options, of, "usage", kIntlUsages, 0) != 0;
  intlNamed(rt, options, of, "localeMatcher", kIntlMatchers, 1);

  const std::string* const typeKey = choice.key("co");
  OnFrame<std::string> wanted(rt, typeKey ? *typeKey : std::string());
  bool fromKey = typeKey != nullptr;
  if (const JSVal v = get("collation"); v != JS_UNDEF) {
    const OnFrame<std::string> name(rt, intlToLower(strView(asPtr<JSString>(toStrVal(rt, v)))));
    if (!intlIsUValStr(name))
      rt->throwRangeError("Invalid collation : " + name);
    if (!typeKey || name != wanted) {
      const bool known = name != "standard" && name != "search" && intl::find_order(choice.locale, name) != intl::kNoOrder;
      if (known)
        wanted = std::string(name), fromKey = false;
    }
  }
  uint8_t order = intl::kNoOrder;
  if (out.search)
    order = intl::find_order(choice.locale, "search");
  else if (!wanted.empty() && wanted != "standard" && wanted != "search")
    order = intl::find_order(choice.locale, wanted);
  const bool ownType = !out.search && order != intl::kNoOrder;
  out.type = ownType ? std::string(wanted) : "default";
  if (order == intl::kNoOrder)
    order = intl::find_order(choice.locale, {});

  intl::CollationOptions o;
  const JSVal numeric = get("numeric");
  const std::string *const numericKey = choice.key("kn"), *const caseKey = choice.key("kf");
  const bool numericOfKey = numericKey && (numericKey->empty() || *numericKey == "true");
  o.numeric = numeric != JS_UNDEF ? isTruthy(numeric) : numericOfKey;
  const bool keepNumeric = numericKey && o.numeric == numericOfKey && (numericOfKey || *numericKey == "false");

  constexpr size_t kUsual = countof(kIntlCaseFirst);
  size_t byCase = intlNamed(rt, options, of, "caseFirst", kIntlCaseFirst, kUsual);
  bool keepCase = false;
  for (size_t i = 0; caseKey && i < kUsual; i++)
    if (*caseKey == kIntlCaseFirst[i] && (byCase == kUsual || byCase == i))
      byCase = i, keepCase = true;
  o.case_first = byCase == kUsual ? intl::Collator::case_first(order) : (intl::CaseFirst)byCase;

  o.sensitivity = (intl::Sensitivity)intlNamed(rt, options, of, "sensitivity", kIntlSensitivities, (size_t)intl::Sensitivity::Variant);
  const JSVal punctuation = get("ignorePunctuation");
  o.ignore_punctuation = punctuation != JS_UNDEF ? isTruthy(punctuation) : intl::Collator::ignores_punctuation(order);

  // The keys of the locale that are used, in the order of the alphabet
  if (keepNumeric)
    intlKeepKey(choice, "kn", numericOfKey ? std::string() : *numericKey);
  if (keepCase)
    intlKeepKey(choice, "kf", *caseKey);
  if (ownType && fromKey)
    intlKeepKey(choice, "co", wanted);
  out.locale = std::move(choice.tag);
  out.order = intl::Collator(order, o);
  rt->gcTop = gf.prev;
  return out;
}

[[gnu::cold]] JSVal natIntlColResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlCollator* const col = intlThisCollator(rt, th, "resolvedOptions");
  const intl::CollationOptions& options = col->order.options();
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", col->locale);
  intlSetText(rt, o, "usage", kIntlUsages[col->search]);
  intlSetText(rt, o, "sensitivity", kIntlSensitivities[(size_t)options.sensitivity]);
  rt->setObjProp(o, rt->internProp("ignorePunctuation"), options.ignore_punctuation ? JS_TRUE : JS_FALSE);
  intlSetText(rt, o, "collation", col->type);
  rt->setObjProp(o, rt->internProp("numeric"), options.numeric ? JS_TRUE : JS_FALSE);
  intlSetText(rt, o, "caseFirst", kIntlCaseFirst[(size_t)options.case_first]);
  return fromPtr(TAG_OBJ, o);
}

// localeCompare() is called in loops: the order of the last locale is kept
double intlCompareTexts(JSRuntime* rt, std::string_view a, std::string_view b, JSVal locales, JSVal options) {
  if (options != JS_UNDEF || (locales != JS_UNDEF && !isTag(locales, TAG_STR)))
    return intlCollator(rt, locales, options).order.compare(a, b);
  thread_local struct {
    std::string given;
    intl::Collator order;
  } last;
  const std::string_view given = locales == JS_UNDEF ? std::string_view() : strView(asPtr<JSString>(locales));
  if (last.given != given || (locales != JS_UNDEF && given.empty())) {
    last.order = intlCollator(rt, locales, JS_UNDEF).order;
    last.given = given;
  }
  return last.order.compare(a, b);
}
