// rivr - Intl.ListFormat, RelativeTimeFormat, DisplayNames and DurationFormat, over lib/intl
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.h, included there.
#pragma once

inline constexpr const char *kIntlMatchers[] = {"lookup", "best fit"}, *kIntlFallbacks[] = {"code", "none"}, *kIntlDialects[] = {"dialect", "standard"};

// ECMA-402 9.2.11, GetOptionsObject
inline JSVal intlOptionsObject(JSRuntime* rt, JSVal v) {
  if (v != JS_UNDEF && !isObjectLike(v))
    rt->throwTypeError("Incorrect options information provided");
  return v;
}
template <class T, NativeKind Kind>
T* intlThis(JSRuntime* rt, JSVal th, const char* of, const char* name) {
  T* const self = asNativeVal<T, Kind>(th);
  if (!self)
    rt->throwTypeError("Method Intl." + std::string(of) + ".prototype." + name + " called on incompatible receiver");
  return self;
}
template <class T, NativeKind Kind>
JSVal intlObject(JSRuntime* rt, JSObject* proto, T&& made) {
  JSObject* const o = rt->newObject(0, proto);
  attachNative<T, Kind>(o, std::move(made));
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.ListFormat ---
struct JSIntlListFmt {
  std::string locale;
  intl::ListType type;
  intl::Width width;
  intl::ListFormat format;
};
[[gnu::noinline, gnu::cold]] JSVal natIntlListCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
intl::Parts intlListText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts);
inline JSVal natIntlListFormat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlListText(rt, th, "format", a, n, false).text));
}
inline JSVal natIntlListFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlListText(rt, th, "formatToParts", a, n, true), false);
}
[[gnu::cold]] inline JSVal natIntlListResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const lf = intlThis<JSIntlListFmt, NK_INTL_LIST>(rt, th, "ListFormat", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", lf->locale);
  intlSetText(rt, o, "type", intl::kListTypeNames[(size_t)lf->type]);
  intlSetText(rt, o, "style", intl::kWidthNames[(size_t)lf->width]);
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.RelativeTimeFormat ---
struct JSIntlRelTimeFmt {
  std::string locale;
  intl::RelativeFormat format;
};
inline constexpr const char* kIntlNumeric[] = {"always", "auto"};
[[gnu::noinline, gnu::cold]] JSVal natIntlRtfCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
intl::Parts intlRelativeText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts);
inline JSVal natIntlRtfFormat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlRelativeText(rt, th, "format", a, n, false).text));
}
inline JSVal natIntlRtfFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return intlPartsArray(rt, intlRelativeText(rt, th, "formatToParts", a, n, true), false, intl::data::kRelativeUnits);
}
[[gnu::cold]] inline JSVal natIntlRtfResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const rtf = intlThis<JSIntlRelTimeFmt, NK_INTL_RTF>(rt, th, "RelativeTimeFormat", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", rtf->locale);
  intlSetText(rt, o, "style", intl::kWidthNames[(size_t)rtf->format.width()]);
  intlSetText(rt, o, "numeric", kIntlNumeric[rtf->format.words()]);
  intlSetText(rt, o, "numberingSystem", intl::data::kSystems[rtf->format.system()].name);
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.DisplayNames ---
struct JSIntlDisplayNames {
  std::string locale;
  intl::DisplayNames names;
  bool code;  // is given if there is no name
};
[[gnu::noinline, gnu::cold]] JSVal natIntlDispCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
bool intlCanonicalCode(intl::NameType type, std::string& code);
inline JSVal natIntlDispOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  const auto* const dn = intlThis<JSIntlDisplayNames, NK_INTL_DISP>(rt, th, "DisplayNames", "of");
  const JSVal given = toStrVal(rt, n > 0 ? a[0] : JS_UNDEF);
  OnFrame<std::string> code(rt, strView(asPtr<JSString>(given)));
  if (!intlCanonicalCode(dn->names.type(), code))
    rt->throwRangeError("Invalid argument to Intl.DisplayNames.prototype.of");
  const std::string name = dn->names.of(code);
  return name.empty() && !dn->code ? JS_UNDEF : fromPtr(TAG_STR, rt->newString(name.empty() ? code : name));
}
[[gnu::cold]] inline JSVal natIntlDispResolved(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  const auto* const dn = intlThis<JSIntlDisplayNames, NK_INTL_DISP>(rt, th, "DisplayNames", "resolvedOptions");
  JSObject* o = rt->newObject(0, rt->objProto);
  intlSetText(rt, o, "locale", dn->locale);
  intlSetText(rt, o, "style", intl::kWidthNames[(size_t)dn->names.width()]);
  intlSetText(rt, o, "type", intl::kNameTypeNames[(size_t)dn->names.type()]);
  intlSetText(rt, o, "fallback", kIntlFallbacks[!dn->code]);
  if (dn->names.type() == intl::NameType::Language)
    intlSetText(rt, o, "languageDisplay", kIntlDialects[!dn->names.dialects()]);
  return fromPtr(TAG_OBJ, o);
}

// --- Intl.DurationFormat ---
struct JSIntlDurationFmt {
  std::string locale;
  size_t style;
  intl::DurationFormat format;
};
inline constexpr const char *kIntlDurationStyles[] = {"long", "short", "narrow", "digital"}, *kIntlUnitStyles[] = {"long", "short", "narrow", "numeric", "2-digit"},
                            *kIntlDisplays[] = {"auto", "always"};
[[gnu::noinline, gnu::cold]] JSVal natIntlDurCtor(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
intl::Duration intlDuration(JSRuntime* rt, JSVal v);
inline intl::Parts intlDurationText(JSRuntime* rt, JSVal th, const char* name, const JSVal* a, u32 n, bool parts) {
  const auto* const df = intlThis<JSIntlDurationFmt, NK_INTL_DUR>(rt, th, "DurationFormat", name);
  intl::Parts out(parts);
  df->format.format(intlDuration(rt, n > 0 ? a[0] : JS_UNDEF), out);
  return out;
}
inline JSVal natIntlDurFormat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  return fromPtr(TAG_STR, rt->newString(intlDurationText(rt, th, "format", a, n, false).text));
}
inline JSVal natIntlDurFormatToParts(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  static constexpr char kUnits[] = "year\0month\0week\0day\0hour\0minute\0second\0millisecond\0microsecond\0nanosecond\0";
  return intlPartsArray(rt, intlDurationText(rt, th, "formatToParts", a, n, true), false, kUnits);
}
[[gnu::cold]] JSVal natIntlDurResolved(JSRuntime* rt, JSVal th, const JSVal*, u32);
