// Time zones of the system: TZif files (RFC 8536) with the rules that follow the last transition.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#pragma once

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <string_view>
#include <vector>

#include <sys/stat.h>

// when a file was last changed: macOS names the POSIX.1-2008 field st_mtimespec
inline const timespec& vmFileModified(const struct stat& st) {
#if defined(__APPLE__)
  return st.st_mtimespec;
#else
  return st.st_mtim;
#endif
}

struct VmTimeZone {
  struct Offset {
    int seconds = 0;  // east of UTC
    bool dst = false;
    std::string abbr;
  };

  std::string name;

  const Offset& at(int64_t utc) const {
    auto it = std::upper_bound(transitions.begin(), transitions.end(), utc, [](int64_t t, const auto& tr) { return t < tr.first; });
    if (it == transitions.end() && hasRule)
      return ruleAt(utc);
    if (it != transitions.begin())
      return types[std::prev(it)->second];
    // Before the first transition: the first type that is no summer time
    for (const Offset& o : types)
      if (!o.dst)
        return o;
    return types.front();
  }

  // Whether the offsets are the same at all times
  bool isSameTime(const VmTimeZone& o) const {
    constexpr int64_t kThreeYears = int64_t{1100} * 86400;  // all that the rules can differ in
    int64_t t = std::min(transitions.empty() ? 0 : transitions.front().first, o.transitions.empty() ? 0 : o.transitions.front().first) - 1;
    const int64_t end = std::max(transitions.empty() ? 0 : transitions.back().first, o.transitions.empty() ? 0 : o.transitions.back().first) + kThreeYears;
    while (t < end && at(t).seconds == o.at(t).seconds) {
      int64_t mine = 0, other = 0;
      const bool more = nextChange(t, mine);
      if (more != o.nextChange(t, other) || mine != other)
        return false;
      if (!more)
        return true;
      t = mine;
    }
    return t >= end;
  }

  // When the offset changes next after a point in time, and when it did last before one; false if it does not
  bool nextChange(int64_t utc, int64_t& out) const {
    for (auto it = std::upper_bound(transitions.begin(), transitions.end(), utc, [](int64_t t, const auto& tr) { return t < tr.first; }); it != transitions.end(); ++it)
      if (isChange(it->first))
        return out = it->first, true;
    const int64_t from = transitions.empty() ? utc : std::max(utc, transitions.back().first);
    for (int64_t y = yearOf(from + ruleStd.seconds); hasRule && !ruleDst.abbr.empty() && y < yearOf(from + ruleStd.seconds) + 3; y++)
      for (const int64_t t : changesOf(y))
        if (t > from && isChange(t))
          return out = t, true;
    return false;
  }
  bool previousChange(int64_t utc, int64_t& out) const {
    for (int64_t y = yearOf(utc + ruleStd.seconds), last = y - 3; hasRule && !ruleDst.abbr.empty() && y > last; y--) {
      const auto at = changesOf(y);
      for (const int64_t t : {at[1], at[0]})
        if (t < utc && (transitions.empty() || t > transitions.back().first) && isChange(t))
          return out = t, true;
    }
    for (auto it = std::lower_bound(transitions.begin(), transitions.end(), utc, [](const auto& tr, int64_t t) { return tr.first < t; }); it != transitions.begin();)
      if (isChange((--it)->first))
        return out = it->first, true;
    return false;
  }

  // The zone of a name in any case, or of an offset such as +02:00. Null if there is none
  static std::shared_ptr<const VmTimeZone> find(std::string_view id) {
    static std::mutex mu;
    static std::map<std::string, std::shared_ptr<const VmTimeZone>, std::less<>> known;
    std::string key(id);
    for (char& c : key)
      c = lower(c);
    std::lock_guard<std::mutex> lock(mu);
    if (auto it = known.find(key); it != known.end())
      return it->second;
    auto z = load(key);
    if (z)
      known.emplace(std::move(key), z);
    return z;
  }

  // Names for UTC, which need no file
  static constexpr const char* kUtcNames[] = {"UTC", "GMT", "Etc/UTC", "Etc/GMT", "Etc/UCT", "UCT", "Zulu", "Etc/Zulu", "Universal", "Etc/Universal", "Greenwich", "Etc/Greenwich",
                                              "GMT0", "GMT+0", "GMT-0", "Etc/GMT0", "Etc/GMT+0", "Etc/GMT-0"};
  static bool isUtc(std::string_view name) { return std::find(std::begin(kUtcNames), std::end(kUtcNames), name) != std::end(kUtcNames); }

  // Name of the zone of the system. offsetNow is for a system that only has rules without a name.
  // It is asked for each date that is written: looked up again only if the setting has changed
  static const std::string& systemName(int offsetNow) {
    thread_local struct {
      std::string tz, name;
      struct stat link;
      int offset;
    } last;
    const char* const tz = getenv("TZ");
    const std::string_view set = tz ? tz : "";
    struct stat link = {};
    if (set.empty())
      lstat("/etc/localtime", &link);
    if (last.name.empty() || last.tz != set || last.offset != offsetNow || last.link.st_ino != link.st_ino ||
        vmFileModified(last.link).tv_sec != vmFileModified(link).tv_sec ||
        vmFileModified(last.link).tv_nsec != vmFileModified(link).tv_nsec) {
      last.name = findSystemName(offsetNow);
      last.tz = set;
      last.link = link;
      last.offset = offsetNow;
    }
    return last.name;
  }

  // The zone of the system, null if the setting names none that is known
  static std::shared_ptr<const VmTimeZone> findSystem() {
    std::string id;
    if (const char* tz = getenv("TZ"); tz && !*tz) {
      id = "UTC";
    } else if (tz) {
      id = *tz == ':' ? tz + 1 : tz;
      if (size_t p = id.rfind("zoneinfo/"); p != std::string::npos)
        id.erase(0, p + 9);
    } else {
      std::error_code ec;
      const std::string target = std::filesystem::canonical("/etc/localtime", ec).string();
      const std::string link = std::filesystem::read_symlink("/etc/localtime", ec).string();
      for (const std::string& path : {link, target})
        if (size_t p = path.find("zoneinfo/"); id.empty() && p != std::string::npos)
          id = path.substr(p + 9);
      if (id.empty())
        std::getline(std::ifstream("/etc/timezone") >> std::ws, id);
    }
    for (const char* sub : {"posix/", "right/"})
      if (id.compare(0, 6, sub) == 0)
        id.erase(0, 6);
    return id.empty() ? nullptr : find(id);
  }

private:
  static std::string findSystemName(int offsetNow) {
    if (const auto z = findSystem())
      return isUtc(z->name) ? "UTC" : z->name;
    const int h = offsetNow / 3600;
    return h == 0 ? "UTC" : std::string("Etc/GMT") + (h > 0 ? "-" : "+") + std::to_string(std::abs(h));
  }

  struct RuleDate {
    char kind = 'M';  // M month.week.day, J day without 29 February, 0 day of the year
    int month = 0, week = 0, day = 0, time = 7200;
  };

  std::vector<std::pair<int64_t, uint8_t>> transitions;
  std::vector<Offset> types;
  bool hasRule = false;
  Offset ruleStd, ruleDst;  // without summer time ruleDst has no name
  RuleDate toDst, toStd;

  static char lower(char c) { return c >= 'A' && c <= 'Z' ? (char)(c + 32) : c; }
  static bool isSame(std::string_view lowered, std::string_view name) {
    return lowered.size() == name.size() && std::equal(name.begin(), name.end(), lowered.begin(), [](char a, char b) { return lower(a) == b; });
  }

  static int64_t daysFromCivil(int64_t y, int m, int d) {
    y -= m <= 2;
    const int64_t era = (y >= 0 ? y : y - 399) / 400;
    const int64_t yoe = y - era * 400, doy = (153 * (m + (m > 2 ? -3 : 9)) + 2) / 5 + d - 1;
    return era * 146097 + yoe * 365 + yoe / 4 - yoe / 100 + doy - 719468;
  }
  static int64_t yearOf(int64_t utc) {
    int64_t days = utc / 86400 - (utc % 86400 < 0), y = 1970 + days * 400 / 146097 - 1;
    while (daysFromCivil(y + 1, 1, 1) <= days)
      y++;
    while (daysFromCivil(y, 1, 1) > days)
      y--;
    return y;
  }
  static bool isLeap(int64_t y) { return y % 4 == 0 && (y % 100 != 0 || y % 400 == 0); }

  // Local seconds since 1970 of the change in a year
  static int64_t ruleTime(const RuleDate& r, int64_t y) {
    int64_t day;
    if (r.kind == 'M') {
      const int64_t first = daysFromCivil(y, r.month, 1);
      const int wday = (int)(((first + 4) % 7 + 7) % 7);
      day = first + (r.day - wday + 7) % 7 + (r.week - 1) * 7;
      const int64_t next = r.month == 12 ? daysFromCivil(y + 1, 1, 1) : daysFromCivil(y, r.month + 1, 1);
      while (day >= next)
        day -= 7;
    } else {
      day = daysFromCivil(y, 1, 1) + (r.kind == 'J' ? r.day - 1 + (isLeap(y) && r.day >= 60) : r.day);
    }
    return day * 86400 + r.time;
  }
  const Offset& ruleAt(int64_t utc) const {
    if (ruleDst.abbr.empty())
      return ruleStd;
    const int64_t y = yearOf(utc + ruleStd.seconds);
    const int64_t on = ruleTime(toDst, y) - ruleStd.seconds, off = ruleTime(toStd, y) - ruleDst.seconds;
    const bool dst = on < off ? utc >= on && utc < off : utc >= on || utc < off;
    return dst ? ruleDst : ruleStd;
  }

  bool isChange(int64_t utc) const { return at(utc).seconds != at(utc - 1).seconds; }
  // Of the rule in a year, in the order of time
  std::array<int64_t, 2> changesOf(int64_t y) const {
    const int64_t on = ruleTime(toDst, y) - ruleStd.seconds, off = ruleTime(toStd, y) - ruleDst.seconds;
    return {std::min(on, off), std::max(on, off)};
  }

  struct RuleReader {
    std::string_view s;
    bool eat(char c) {
      if (s.empty() || s[0] != c)
        return false;
      s.remove_prefix(1);
      return true;
    }
    bool number(int& v) {
      size_t n = 0;
      for (v = 0; n < s.size() && n < 4 && s[n] >= '0' && s[n] <= '9'; n++)
        v = v * 10 + (s[n] - '0');
      s.remove_prefix(n);
      return n > 0;
    }
    bool abbr(std::string& out) {
      const bool quoted = eat('<');
      size_t n = 0;
      while (n < s.size() && (quoted ? s[n] != '>' : (s[n] >= 'A' && s[n] <= 'Z') || (s[n] >= 'a' && s[n] <= 'z')))
        n++;
      out = s.substr(0, n);
      s.remove_prefix(n);
      return n > 0 && (!quoted || eat('>'));
    }
    bool seconds(int& v) {
      const bool neg = eat('-');
      if (!neg)
        eat('+');
      int h = 0, m = 0, sec = 0;
      if (!number(h) || (eat(':') && (!number(m) || (eat(':') && !number(sec)))))
        return false;
      v = (h * 3600 + m * 60 + sec) * (neg ? -1 : 1);
      return true;
    }
    bool date(RuleDate& d) {
      if (eat('M')) {
        if (!number(d.month) || !eat('.') || !number(d.week) || !eat('.') || !number(d.day) || d.month < 1 || d.month > 12 || d.day > 6)
          return false;
      } else {
        d.kind = eat('J') ? 'J' : '0';
        if (!number(d.day))
          return false;
      }
      return !eat('/') || seconds(d.time);
    }
  };
  bool parseRule(std::string_view text) {
    RuleReader r{text};
    int off = 0;
    if (!r.abbr(ruleStd.abbr) || !r.seconds(off))
      return false;
    ruleStd.seconds = -off;
    if (r.s.empty())
      return true;
    ruleDst.dst = true;
    if (!r.abbr(ruleDst.abbr))
      return false;
    ruleDst.seconds = ruleStd.seconds + 3600;
    if (!r.s.empty() && r.s[0] != ',') {
      if (!r.seconds(off))
        return false;
      ruleDst.seconds = -off;
    }
    return r.eat(',') && r.date(toDst) && r.eat(',') && r.date(toStd) && r.s.empty();
  }

  // Ireland's law and others call the winter the other time: DST is here what is ahead of the time next to it
  void warmIsSummer() {
    if (!ruleDst.abbr.empty() && ruleDst.seconds < ruleStd.seconds)
      std::swap(ruleStd.dst, ruleDst.dst);
    const auto of = [&](size_t i) -> const Offset& { return types[transitions[i].second]; };
    std::vector<uint8_t> after;
    std::map<std::pair<uint8_t, bool>, uint8_t> made;
    const size_t count = types.size();
    for (size_t i = 0; i < transitions.size(); i++) {
      const Offset& o = of(i);
      bool dst = o.dst;
      for (size_t j : {i - 1, i + 1})
        if (j < transitions.size() && of(j).dst != o.dst && (of(j).seconds > o.seconds) == o.dst && of(j).seconds != o.seconds)
          dst = !o.dst;
      uint8_t type = transitions[i].second;
      if (dst != o.dst) {
        auto [it, added] = made.try_emplace({type, dst}, (uint8_t)(count + made.size()));
        if (added && count + made.size() > 256) {
          made.erase(it);
        } else {
          type = it->second;
        }
      }
      after.push_back(type);
    }
    types.resize(count + made.size());
    for (const auto& [from, to] : made) {
      types[to] = types[from.first];
      types[to].dst = from.second;
    }
    for (size_t i = 0; i < after.size(); i++)
      transitions[i].second = after[i];
  }
  bool parseFile(const std::string& f) {
    auto be = [&](size_t p, int n) {
      uint64_t v = 0;
      for (int i = 0; i < n; i++)
        v = v << 8 | (uint8_t)f[p + (size_t)i];
      return n == 4 ? (int64_t)(int32_t)v : (int64_t)v;
    };
    size_t pos = 0;
    for (int size = 4;; size = 8) {
      if (f.size() < pos + 44 || f.compare(pos, 4, "TZif") != 0)
        return false;
      const char version = f[pos + 4];
      size_t n[6];
      for (int i = 0; i < 6; i++)
        n[i] = (size_t)(uint32_t)be(pos + 20 + (size_t)i * 4, 4);
      const auto [utCnt, stdCnt, leapCnt, timeCnt, typeCnt, charCnt] = n;
      const size_t times = pos + 44, idx = times + timeCnt * (size_t)size, tt = idx + timeCnt, chars = tt + typeCnt * 6;
      const size_t end = chars + charCnt + leapCnt * ((size_t)size + 4) + stdCnt + utCnt;
      if (end > f.size())
        return false;
      if (size == 4 && version >= '2') {
        pos = end;
        continue;
      }
      if (typeCnt == 0)
        return false;
      for (size_t i = 0; i < typeCnt; i++) {
        const size_t a = (uint8_t)f[tt + i * 6 + 5];
        types.push_back({(int)be(tt + i * 6, 4), f[tt + i * 6 + 4] != 0, a < charCnt ? std::string(f.c_str() + chars + a) : std::string()});
      }
      for (size_t i = 0; i < timeCnt; i++) {
        const uint8_t type = (uint8_t)f[idx + i];
        if (type >= typeCnt)
          return false;
        transitions.emplace_back(be(times + i * (size_t)size, size), type);
      }
      if (size == 8 && end < f.size() && f[end] == '\n')
        if (size_t nl = f.find('\n', end + 1); nl != std::string::npos)
          hasRule = parseRule(std::string_view(f).substr(end + 1, nl - end - 1));
      warmIsSummer();
      return true;
    }
  }

  static std::shared_ptr<const VmTimeZone> load(const std::string& key) {
    auto z = std::make_shared<VmTimeZone>();
    auto fixed = [&](std::string name, int seconds) {
      z->types.push_back({seconds, false, name});
      z->name = std::move(name);
      return z;
    };
    for (const char* name : kUtcNames)
      if (isSame(key, name)) {
        fixed("UTC", 0)->name = name;
        return z;
      }
    if (!key.empty() && (key[0] == '+' || key[0] == '-')) {
      std::string d;
      for (size_t i = 1; i < key.size(); i++) {
        if (key[i] == ':' && i == 3 && key.size() == 6)
          continue;
        if (key[i] < '0' || key[i] > '9')
          return nullptr;
        d += key[i];
      }
      if (d.size() == 2)
        d += "00";
      if (d.size() != 4 || d.substr(0, 2) > "23" || d.substr(2) > "59")
        return nullptr;
      const int sec = std::stoi(d.substr(0, 2)) * 3600 + std::stoi(d.substr(2)) * 60;
      return fixed((key[0] == '-' && sec ? "-" : "+") + d.substr(0, 2) + ":" + d.substr(2), key[0] == '-' ? -sec : sec);
    }
    // Each part of the name is looked up in its directory, which also finds the spelling
    std::error_code ec;
    std::filesystem::path path;
    for (const char* dir : {"/usr/share/zoneinfo", "/usr/lib/zoneinfo", "/usr/share/lib/zoneinfo"})
      if (path.empty() && std::filesystem::is_directory(dir, ec))
        path = dir;
    if (path.empty())
      return nullptr;
    for (size_t start = 0; start <= key.size();) {
      const size_t end = std::min(key.find('/', start), key.size());
      const std::string_view part = std::string_view(key).substr(start, end - start);
      std::string found;
      if (!part.empty() && part[0] != '.' && (start || (part != "posix" && part != "right" && part != "posixrules" && part != "localtime")))
        for (const auto& e : std::filesystem::directory_iterator(path, ec)) {
          const std::string f = e.path().filename().string();
          if (isSame(part, f)) {
            found = f;
            break;
          }
        }
      if (found.empty())
        return nullptr;
      path /= found;
      z->name += (start ? "/" : "") + found;
      start = end + 1;
    }
    if (!std::filesystem::is_regular_file(path, ec))
      return nullptr;
    std::ifstream in(path, std::ios::binary);
    const std::string data((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
    return z->parseFile(data) ? z : nullptr;
  }
};
