// rivr - what Intl.Locale says of a locale (ECMA-402 15.5), over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

inline intl::Place intlPlaceOf(const JSIntlLocale& loc) {
  const std::string *rg = loc.findUKey("rg"), *sd = loc.findUKey("sd");
  return intl::Place(loc, rg ? std::string_view(*rg) : std::string_view(), sd ? std::string_view(*sd) : std::string_view());
}
// The value of a key of the locale goes before what each(put) finds
template <class Each>
JSVal intlLocaleList(JSRuntime* rt, JSVal th, const char* what, const char* key, Each&& each) {
  const JSIntlLocale& loc = *requireIntlLocale(rt, th, what);
  OnFrame<std::vector<std::string>> out(rt);
  if (const std::string* own = loc.findUKey(key))
    out.push_back(*own);
  else
    each(loc, [&](std::string_view one) { out.emplace_back(one); });
  return intlTextArray(rt, out);
}
[[gnu::cold]] inline JSVal natIntlLocaleGetCalendars(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getCalendars", "ca", [](const JSIntlLocale& loc, auto&& put) {
    const intl::Place place = intlPlaceOf(loc);
    for (const char c : place.calendars())
      intl::each_text(intl::data::kCalendars, [&](size_t i, std::string_view name) { return i == size_t(c - 'a') && (put(name), true); });
  });
}
[[gnu::cold]] inline JSVal natIntlLocaleGetCollations(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getCollations", "co", [](const JSIntlLocale& loc, auto&& put) {
    std::string_view name = loc.baseName;
    std::vector<std::string_view> found;
    intl::each_collation(intl::best_available(name), [&](std::string_view type) { found.push_back(type); });
    std::sort(found.begin(), found.end());
    for (const std::string_view type : found)
      put(type);
  });
}
[[gnu::cold]] inline JSVal natIntlLocaleGetHourCycles(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getHourCycles", "hc", [](const JSIntlLocale& loc, auto&& put) {
    const intl::Place place = intlPlaceOf(loc);
    for (const char c : place.hours())
      put(c == 'h' ? "h12" : c == 'K' ? "h11" : c == 'k' ? "h24" : "h23");
  });
}
[[gnu::cold]] inline JSVal natIntlLocaleGetNumberingSystems(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getNumberingSystems", "nu", [](const JSIntlLocale& loc, auto&& put) {
    std::string_view name = loc.baseName;
    put(intl::data::kSystems[intl::default_system(intl::best_available(name))].name);
  });
}
[[gnu::cold]] inline JSVal natIntlLocaleGetTimeZones(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlLocale& loc = *requireIntlLocale(rt, th, "getTimeZones");
  if (loc.region.empty())
    return JS_UNDEF;
  OnFrame<std::vector<std::string>> out(rt);
  intl::each_zone_of(loc.region, [&](std::string_view name) { out.emplace_back(name); });
  return intlTextArray(rt, out);
}
[[gnu::cold]] inline JSVal natIntlLocaleGetTextInfo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const std::optional<bool> leftwards = intl::right_to_left(*requireIntlLocale(rt, th, "getTextInfo"));
  JSObject* const o = rt->newObject(0, rt->objProto);
  if (leftwards)
    intlSetText(rt, o, "direction", *leftwards ? "rtl" : "ltr");
  else
    rt->setObjProp(o, rt->internProp("direction"), JS_UNDEF);
  return fromPtr(TAG_OBJ, o);
}
[[gnu::cold]] JSVal natIntlLocaleGetWeekInfo(JSRuntime* rt, JSVal th, const JSVal*, u32);
