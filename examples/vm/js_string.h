// rivr - methods of String.prototype that read the text: places count in UTF-16 units, the text is WTF-8
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Part of jsjit.cc, included there.
#pragma once

// `this` as a string, and the arguments converted in the order the methods ask for them
struct StrCall {
  JSRuntime* rt;
  const JSVal* a;
  u32 n;
  JSVal roots[3];
  GcFrame gf;

#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic push
#pragma GCC diagnostic ignored "-Wdangling-pointer"  // done() and errors take the frame back
#endif
  StrCall(JSRuntime* r, JSVal th, const JSVal* args, u32 nargs, const char* name)
      : rt(r), a(args), n(nargs), roots{th, JS_UNDEF, JS_UNDEF}, gf{r->gcTop, roots, 3} {
    if (__builtin_expect(isNullish(th), 0))
      rt->throwTypeError("String.prototype." + std::string(name) + " called on null or undefined");
    rt->gcTop = &gf;
    if (__builtin_expect(!isTag(th, TAG_STR), 0))
      roots[0] = toStrVal(rt, th);
  }
#if defined(__GNUC__) && !defined(__clang__)
#pragma GCC diagnostic pop
#endif
  StrCall(const StrCall&) = delete;
  StrCall& operator=(const StrCall&) = delete;

  // Each method returns through this
  JSVal done(JSVal v) const {
    rt->gcTop = gf.prev;
    return v;
  }

  JSString* self() const { return asPtr<JSString>(roots[0]); }
  std::string_view text() const { return strView(self()); }
  JSVal arg(u32 i) const { return i < n ? a[i] : JS_UNDEF; }
  bool ascii() const { return strView(self()), (self()->flags & STR_ASCII) != 0; }
  int64_t len() const { return rt->strU16Len(self()); }
  // ToIntegerOrInfinity, with numbers far beyond every length for the infinities
  int64_t integer(u32 i) const {
    const JSVal v = arg(i);
    return isNum(v) ? idxFromNum(asNum(v)) : v == JS_UNDEF ? 0 : idxFromNum(rt->toNumberVal(v));
  }
  // An argument converted to a string, held in a root of its own
  JSString* string(u32 i, u32 root = 1) {
    roots[root] = toStrVal(rt, arg(i));
    return asPtr<JSString>(roots[root]);
  }
  JSVal unit(int32_t cu) const {
    return fromPtr(TAG_STR, (u32)cu < 256 ? rt->asciiStrs[(u32)cu] : rt->newString(utf16UnitToStr(cu)));
  }
  JSVal part(int64_t from, int64_t to) const {
    if (from >= to)
      return fromPtr(TAG_STR, rt->emptyStr);
    if (from == 0 && to >= len())
      return roots[0];
    if (ascii())
      return fromPtr(TAG_STR, rt->partOf(self(), (u32)from, (u32)(to - from)));
    return fromPtr(TAG_STR, rt->newString(rt->strU16Slice(self(), from, to)));
  }
};

static JSVal natStrAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "at");
  int64_t i = c.integer(0);
  if (i < 0)
    i += c.len();
  const int32_t cu = rt->strU16CharCodeAt(c.self(), i);
  return c.done(cu < 0 ? JS_UNDEF : c.unit(cu));
}
static JSVal natStrCharCodeAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "charCodeAt");
  const int64_t i = c.integer(0);
  const int32_t cu = rt->strU16CharCodeAt(c.self(), i);
  return c.done(fromNum(cu < 0 ? std::nan("") : (double)cu));
}
static JSVal natStrCharAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "charAt");
  const int64_t i = c.integer(0);
  const int32_t cu = rt->strU16CharCodeAt(c.self(), i);
  return c.done(cu < 0 ? fromPtr(TAG_STR, rt->emptyStr) : c.unit(cu));
}
static JSVal natStrCodePointAt(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "codePointAt");
  const int64_t i = c.integer(0);
  if (const JSString* str = c.self(); i >= 0 && str->len <= 64 && !(str->flags & STR_ASCII)) {
    const std::string_view sv = strView(str);
    const VmUtf16Pos at = vmUtf16ToByte(sv, (size_t)i);
    if (at.byte >= sv.size())
      return c.done(JS_UNDEF);
    size_t k = at.byte;
    const uint32_t cp = vmTakeChar(sv, k);
    return c.done(fromNum(at.low ? 0xdc00 + (cp & 0x3ff) : cp));
  }
  const int32_t cu = rt->strU16CharCodeAt(c.self(), i);
  if (cu < 0)
    return c.done(JS_UNDEF);
  if (cu >= 0xd800 && cu < 0xdc00)
    if (const int32_t lo = rt->strU16CharCodeAt(c.self(), i + 1); lo >= 0xdc00 && lo < 0xe000)
      return c.done(fromNum((double)(0x10000 + ((cu - 0xd800) << 10) + (lo - 0xdc00))));
  return c.done(fromNum((double)cu));
}

static JSVal natStrSlice(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "slice");
  const int64_t len = c.len(), from = clampIdx(c.integer(0), len);
  return c.done(c.part(from, c.arg(1) == JS_UNDEF ? len : clampIdx(c.integer(1), len)));
}
static JSVal natStrSubstring(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "substring");
  const int64_t len = c.len(), from = std::clamp<int64_t>(c.integer(0), 0, len);
  const int64_t to = c.arg(1) == JS_UNDEF ? len : std::clamp<int64_t>(c.integer(1), 0, len);
  return c.done(c.part(std::min(from, to), std::max(from, to)));
}
static JSVal natStrSubstr(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "substr");
  const int64_t len = c.len(), from = clampIdx(c.integer(0), len);
  return c.done(c.part(from, c.arg(1) == JS_UNDEF ? len : std::min(len, from + std::clamp<int64_t>(c.integer(1), 0, len))));
}

static JSVal natStrIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "indexOf");
  const std::string_view sub = strView(c.string(0));
  const int64_t len = c.len(), from = std::clamp<int64_t>(c.integer(1), 0, len);
  if (sub.empty())
    return c.done(fromNum((double)from));
  VmUtf16Pos at;
  if (!utf16Find(c.text(), sub, rt->strU16ToByte(c.self(), (size_t)from), false, at))
    return c.done(fromNum(-1.0));
  return c.done(fromNum((double)rt->strByteToU16(c.self(), at)));
}
static JSVal natStrLastIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "lastIndexOf");
  const std::string_view sub = strView(c.string(0));
  const double d = c.arg(1) == JS_UNDEF ? HUGE_VAL : rt->toNumberVal(c.arg(1));
  const int64_t len = c.len(), from = std::isnan(d) ? len : std::clamp<int64_t>(idxFromNum(d), 0, len);
  if (sub.empty())
    return c.done(fromNum((double)from));
  VmUtf16Pos at;
  if (!utf16Find(c.text(), sub, rt->strU16ToByte(c.self(), (size_t)from), true, at))
    return c.done(fromNum(-1.0));
  return c.done(fromNum((double)rt->strByteToU16(c.self(), at)));
}

// The text to look for, which must not be a regular expression
static std::string_view searchText(StrCall& c, const char* name) {
  if (isRegExpArg(c.rt, c.arg(0)))
    c.rt->throwTypeError("First argument to String.prototype." + std::string(name) + " must not be a regular expression");
  return strView(c.string(0));
}
static JSVal natStrIncludes(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "includes");
  const std::string_view sub = searchText(c, "includes");
  const int64_t from = std::clamp<int64_t>(c.integer(1), 0, c.len());
  VmUtf16Pos at;
  return c.done(sub.empty() || utf16Find(c.text(), sub, rt->strU16ToByte(c.self(), (size_t)from), false, at) ? JS_TRUE : JS_FALSE);
}
static JSVal natStrStartsWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "startsWith");
  const std::string_view sub = searchText(c, "startsWith");
  const int64_t from = std::clamp<int64_t>(c.integer(1), 0, c.len());
  return c.done(utf16HasAt(c.text(), rt->strU16ToByte(c.self(), (size_t)from), sub) ? JS_TRUE : JS_FALSE);
}
static JSVal natStrEndsWith(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "endsWith");
  const std::string_view sub = searchText(c, "endsWith");
  const int64_t len = c.len(), to = c.arg(1) == JS_UNDEF ? len : std::clamp<int64_t>(c.integer(1), 0, len);
  const int64_t from = to - rt->strU16Len(asPtr<JSString>(c.roots[1]));
  return c.done(from >= 0 && utf16HasAt(c.text(), rt->strU16ToByte(c.self(), (size_t)from), sub) ? JS_TRUE : JS_FALSE);
}

static JSVal natStrConcat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "concat");
  for (u32 i = 0; i < n; i++) {
    c.string(i);
    c.roots[0] = rt->evalBin(B_ADD, c.roots[0], c.roots[1]);
  }
  return c.done(c.roots[0]);
}
static JSVal natStrRepeat(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "repeat");
  const double d = c.arg(0) == JS_UNDEF ? 0 : std::trunc(rt->toNumberVal(c.arg(0)));
  if (d < 0 || std::isinf(d))
    rt->throwRangeError("Invalid count value: " + rt->toString(fromNum(d)));
  const std::string_view s = c.text();
  if (!(d > 0) || s.empty())
    return c.done(fromPtr(TAG_STR, rt->emptyStr));
  if (d * (double)s.size() > (double)kMaxStrLen)
    rt->throwRangeError("Invalid string length");
  std::string out;
  out.reserve(s.size() * (size_t)d);
  for (size_t i = (size_t)d; i > 0; i--)
    out += s;
  return c.done(fromPtr(TAG_STR, rt->newString(out)));
}
template <bool Start>
static JSVal natStrPad(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, Start ? "padStart" : "padEnd");
  const int64_t need = (c.arg(0) == JS_UNDEF ? 0 : c.integer(0)) - c.len();
  if (need <= 0)
    return c.done(c.roots[0]);
  c.roots[1] = c.arg(1) == JS_UNDEF ? fromPtr(TAG_STR, rt->asciiStrs[' ']) : toStrVal(rt, c.arg(1));
  JSString* fill = asPtr<JSString>(c.roots[1]);
  const int64_t units = rt->strU16Len(fill);
  if (units == 0)
    return c.done(c.roots[0]);
  const std::string_view s = c.text(), f = strView(fill);
  if ((double)need / (double)units * (double)f.size() + (double)s.size() > (double)kMaxStrLen)
    rt->throwRangeError("Invalid string length");
  std::string out;
  out.reserve(s.size() + (size_t)(need / units + 1) * f.size());
  if (!Start)
    out = s;
  for (int64_t i = need / units; i > 0; i--)
    out += f;
  out += rt->strU16Slice(fill, 0, need % units);
  if (Start)
    out += s;
  return c.done(fromPtr(TAG_STR, rt->newString(out)));
}
template <bool Head, bool Tail>
static JSVal natStrTrimEnds(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, !Tail ? "trimStart" : !Head ? "trimEnd" : "trim");
  const std::string_view s = c.text(), t = trimWs(s, Head, Tail);
  if (t.size() == s.size())
    return c.done(c.roots[0]);
  return c.done(fromPtr(TAG_STR, c.ascii() ? rt->partOf(c.self(), (u32)(t.data() - s.data()), (u32)t.size()) : rt->newString(t)));
}

// Locale: the methods that take a language, whose rules differ for a few
template <bool Upper, bool Locale>
static JSVal natStrCase(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, Upper ? (Locale ? "toLocaleUpperCase" : "toUpperCase") : (Locale ? "toLocaleLowerCase" : "toLowerCase"));
  utf8::Language lang = utf8::Language::Other;
  if (Locale && c.arg(0) != JS_UNDEF)
    if (const auto list = canonicalizeLocaleList(rt, c.arg(0)); !list.empty())
      lang = utf8::language(list[0].data(), list[0].size());
  const std::string_view s = c.text();
  if (!c.ascii() || lang == utf8::Language::Turkish)
    return c.done(fromPtr(TAG_STR, rt->newString(Upper ? utf8::to_upper(s, lang) : utf8::to_lower(s, lang))));
  size_t i = 0;
  while (i < s.size() && !(Upper ? s[i] >= 'a' && s[i] <= 'z' : s[i] >= 'A' && s[i] <= 'Z'))
    i++;
  if (i == s.size())
    return c.done(c.roots[0]);
  std::string out(s);
  for (char& ch : out)
    ch = (char)(ch ^ ((u8)(ch - (Upper ? 'a' : 'A')) < 26 ? 32 : 0));
  return c.done(fromPtr(TAG_STR, rt->newStringRaw(out.data(), (u32)out.size())));
}

static bool strHasLoneHalf(const StrCall& c) {
  const std::string_view s = c.text();
  return !c.ascii() && utf8::find_half(s.data(), s.size()) < s.size();
}
static JSVal natStrIsWellFormed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "isWellFormed");
  return c.done(strHasLoneHalf(c) ? JS_FALSE : JS_TRUE);
}
static JSVal natStrToWellFormed(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "toWellFormed");
  if (!strHasLoneHalf(c))
    return c.done(c.roots[0]);
  std::string out(c.text());
  vmReplaceHalves(out);
  return c.done(fromPtr(TAG_STR, rt->newString(out)));
}
static JSVal natStrLocaleCompare(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "localeCompare");
  JSString* other = c.string(0);
  return c.done(fromNum(intlCompareTexts(rt, c.text(), strView(other), c.arg(1), c.arg(2))));
}
static JSVal natStrNormalize(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  StrCall c(rt, th, a, n, "normalize");
  const std::string_view form = c.arg(0) == JS_UNDEF ? std::string_view("NFC") : strView(c.string(0));
  using utf8::Form;
  const Form to = form == "NFC" ? Form::C : form == "NFD" ? Form::D : form == "NFKC" ? Form::KC : Form::KD;
  if (to == Form::KD && form != "NFKD")
    rt->throwRangeError("The normalization form should be one of NFC, NFD, NFKC, NFKD.");
  return c.done(c.ascii() ? c.roots[0] : fromPtr(TAG_STR, rt->newString(utf8::normalized(c.text(), to))));
}
