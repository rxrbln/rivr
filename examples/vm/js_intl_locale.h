// rivr - what Intl.Locale says of a locale (ECMA-402 15.5), over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
#pragma once

static intl::Place intlPlaceOf(const JSIntlLocale& loc) {
  const std::string *rg = loc.findUKey("rg"), *sd = loc.findUKey("sd");
  return intl::Place(loc, rg ? std::string_view(*rg) : std::string_view(), sd ? std::string_view(*sd) : std::string_view());
}
// The value of a key of the locale goes before what each(put) finds
template <class Each>
static JSVal intlLocaleList(JSRuntime* rt, JSVal th, const char* what, const char* key, Each&& each) {
  const JSIntlLocale& loc = *requireIntlLocale(rt, th, what);
  OnFrame<std::vector<std::string>> out(rt);
  if (const std::string* own = loc.findUKey(key))
    out.push_back(*own);
  else
    each(loc, [&](std::string_view one) { out.emplace_back(one); });
  return intlTextArray(rt, out);
}
[[gnu::cold]] static JSVal natIntlLocaleGetCalendars(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getCalendars", "ca", [](const JSIntlLocale& loc, auto&& put) {
    const intl::Place place = intlPlaceOf(loc);
    for (const char c : place.calendars())
      intl::each_text(intl::data::kCalendars, [&](size_t i, std::string_view name) { return i == size_t(c - 'a') && (put(name), true); });
  });
}
[[gnu::cold]] static JSVal natIntlLocaleGetCollations(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getCollations", "co", [](const JSIntlLocale& loc, auto&& put) {
    std::string_view name = loc.baseName;
    std::vector<std::string_view> found;
    intl::each_collation(intl::best_available(name), [&](std::string_view type) { found.push_back(type); });
    std::sort(found.begin(), found.end());
    for (const std::string_view type : found)
      put(type);
  });
}
[[gnu::cold]] static JSVal natIntlLocaleGetHourCycles(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getHourCycles", "hc", [](const JSIntlLocale& loc, auto&& put) {
    const intl::Place place = intlPlaceOf(loc);
    for (const char c : place.hours())
      put(c == 'h' ? "h12" : c == 'K' ? "h11" : c == 'k' ? "h24" : "h23");
  });
}
[[gnu::cold]] static JSVal natIntlLocaleGetNumberingSystems(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  return intlLocaleList(rt, th, "getNumberingSystems", "nu", [](const JSIntlLocale& loc, auto&& put) {
    std::string_view name = loc.baseName;
    put(intl::data::kSystems[intl::default_system(intl::best_available(name))].name);
  });
}
[[gnu::cold]] static JSVal natIntlLocaleGetTimeZones(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const JSIntlLocale& loc = *requireIntlLocale(rt, th, "getTimeZones");
  if (loc.region.empty())
    return JS_UNDEF;
  OnFrame<std::vector<std::string>> out(rt);
  intl::each_zone_of(loc.region, [&](std::string_view name) { out.emplace_back(name); });
  return intlTextArray(rt, out);
}
[[gnu::cold]] static JSVal natIntlLocaleGetTextInfo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const std::optional<bool> leftwards = intl::right_to_left(*requireIntlLocale(rt, th, "getTextInfo"));
  JSObject* const o = rt->newObject(0, rt->objProto);
  if (leftwards)
    intlSetText(rt, o, "direction", *leftwards ? "rtl" : "ltr");
  else
    rt->setObjProp(o, rt->internProp("direction"), JS_UNDEF);
  return fromPtr(TAG_OBJ, o);
}
[[gnu::cold]] static JSVal natIntlLocaleGetWeekInfo(JSRuntime* rt, JSVal th, const JSVal*, u32) {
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
