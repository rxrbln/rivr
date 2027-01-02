// rivr - modules of Node.js
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Node.js & Web Standard Runtime APIs (Buffer, path, fs, process, events, EventTarget/Abort, crypto) ---

std::string encodeBytes(const uint8_t* data, size_t len, std::string_view encRaw) {
  std::string enc = encRaw.empty() ? "utf8" : lowerAscii(encRaw);
  if (enc == "utf8" || enc == "utf-8")
    return vmDecodeUtf8({(const char*)data, len});
  if (enc == "hex")
    return vmHexEncode(data, len);
  if (enc == "base64" || enc == "base64url") {
    bool url = (enc == "base64url");
    return vmBase64Encode(data, len, url, !url);
  }
  if (enc == "latin1" || enc == "binary") {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; i++)
      utf8::append(out, data[i]);
    return out;
  }
  if (enc == "ascii") {
    std::string out;
    out.reserve(len);
    for (size_t i = 0; i < len; i++)
      out.push_back((char)(data[i] & 0x7f));
    return out;
  }
  return std::string((const char*)data, len);
}

std::vector<uint8_t> decodeBytes(std::string_view s, std::string_view encRaw) {
  std::string enc = encRaw.empty() ? "utf8" : lowerAscii(encRaw);
  std::vector<uint8_t> out;
  if (enc == "utf8" || enc == "utf-8") {
    out.assign((const uint8_t*)s.data(), (const uint8_t*)s.data() + s.size());
    utf8::replace_halves((char*)out.data(), out.size());
    return out;
  }
  if (enc == "hex") {
    out.reserve(s.size() / 2);
    for (size_t i = 0; i + 1 < s.size(); i += 2) {
      int hi = vmHexVal((uint8_t)s[i]), lo = vmHexVal((uint8_t)s[i + 1]);
      if (hi < 0 || lo < 0)
        break;
      out.push_back((uint8_t)((hi << 4) | lo));
    }
    return out;
  }
  if (enc == "base64" || enc == "base64url") {
    size_t eq = s.find('=');
    std::string_view sv = (eq == std::string_view::npos) ? s : s.substr(0, eq);
    return vmBase64Decode((const uint8_t*)sv.data(), sv.size(), true);
  }
  if (enc == "latin1" || enc == "binary" || enc == "ascii") {
    size_t i = 0;
    while (i < s.size()) {
      const uint32_t cp = vmTakeChar(s, i);
      out.push_back((uint8_t)(cp & 0xff));
    }
    return out;
  }
  out.assign((const uint8_t*)s.data(), (const uint8_t*)s.data() + s.size());
  return out;
}

bool extractByteView(JSVal v, const uint8_t*& ptr, size_t& len) {
  if (isTag(v, TAG_TYPED)) {
    JSTypedArray* t = asPtr<JSTypedArray>(v);
    ptr = (const uint8_t*)t->data;
    len = (size_t)t->len * taElemSize(t->kind);
    return true;
  }
  if (auto* dv = asNativeVal<JSDataView, NK_DATAVIEW>(v)) {
    ptr = dv->data;
    len = dv->byteLen;
    return true;
  }
  if (auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v)) {
    ptr = ab->data;
    len = ab->byteLen;
    return true;
  }
  return false;
}

// --- Buffer (subclasses Uint8Array via TA_BUFFER flag + bufProto -> taProto) ---

[[gnu::noinline, gnu::cold]] JSVal natBufferFrom(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->bufProtoReady)
    rt->initBufProto();
  if (n == 0)
    rt->throwTypeError("Buffer.from requires an argument");
  if (isTag(a[0], TAG_STR)) {
    std::string enc = (n > 1 && a[1] != JS_UNDEF) ? rt->toString(a[1]) : "utf8";
    auto bytes = decodeBytes(strView(asPtr<JSString>(a[0])), enc);
    JSTypedArray* b = rt->newBuffer((u32)bytes.size());
    if (!bytes.empty())
      memcpy(b->data, bytes.data(), bytes.size());
    return fromPtr(TAG_TYPED, b);
  }
  if (auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(a[0])) {
    if (ab->detached)
      rt->throwTypeError("Cannot construct TypedArray on detached ArrayBuffer");
    JSObject* abObj = asPtr<JSObject>(a[0]);
    u32 boff = (n > 1 && a[1] != JS_UNDEF) ? (u32)std::max<int64_t>(0, (int64_t)toNumber(a[1])) : 0u;
    if (boff > ab->byteLen)
      rt->throwRangeError("Invalid Buffer byteOffset");
    u32 len = (n > 2 && a[2] != JS_UNDEF) ? (u32)std::max<int64_t>(0, (int64_t)toNumber(a[2])) : (ab->byteLen - boff);
    if ((uint64_t)boff + len > ab->byteLen)
      rt->throwRangeError("Invalid Buffer length");
    JSTypedArray* b = rt->newTypedFromBuffer(TA_U8, abObj, boff, len);
    b->flags |= TA_BUFFER;
    return fromPtr(TAG_TYPED, b);
  }
  if (isTag(a[0], TAG_TYPED)) {
    JSTypedArray* src = asPtr<JSTypedArray>(a[0]);
    JSTypedArray* b = rt->newBuffer(src->len);
    if (src->kind == TA_U8) {
      if (src->len)
        memcpy(b->data, src->data, src->len);
    } else {
      for (u32 i = 0; i < src->len; i++)
        ((uint8_t*)b->data)[i] = (uint8_t)(toInt32(rt->getElem(a[0], fromNum((double)i))) & 0xff);
    }
    return fromPtr(TAG_TYPED, b);
  }
  if (isTag(a[0], TAG_ARR)) {
    JSArray* src = asPtr<JSArray>(a[0]);
    JSTypedArray* b = rt->newBuffer(src->len);
    for (u32 i = 0; i < src->len; i++)
      ((uint8_t*)b->data)[i] = (uint8_t)(toInt32(rt->arrGetAt(src, i)) & 0xff);
    return fromPtr(TAG_TYPED, b);
  }
  if (isTag(a[0], TAG_OBJ)) {
    JSVal lenV = rt->getProp(a[0], rt->propLength);
    if (isNum(lenV)) {
      u32 len = (u32)std::max<int64_t>(0, (int64_t)asNum(lenV));
      JSTypedArray* b = rt->newBuffer(len);
      for (u32 i = 0; i < len; i++)
        ((uint8_t*)b->data)[i] = (uint8_t)(toInt32(rt->getElem(a[0], fromNum((double)i))) & 0xff);
      return fromPtr(TAG_TYPED, b);
    }
  }
  rt->throwTypeError("First argument to Buffer.from must be a string, Buffer, ArrayBuffer, Array, or TypedArray");
}

JSVal natBufferAlloc(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int64_t sz = n > 0 ? (int64_t)toNumber(a[0]) : 0;
  if (sz < 0)
    rt->throwRangeError("Invalid Buffer size");
  JSTypedArray* b = rt->newBuffer((u32)sz);
  if (sz > 0 && n > 1 && a[1] != JS_UNDEF) {
    uint8_t* dst = (uint8_t*)b->data;
    if (isNum(a[1])) {
      memset(dst, (uint8_t)(toInt32(a[1]) & 0xff), (size_t)sz);
    } else if (isTag(a[1], TAG_STR)) {
      std::string enc = (n > 2 && a[2] != JS_UNDEF) ? rt->toString(a[2]) : "utf8";
      auto pat = decodeBytes(strView(asPtr<JSString>(a[1])), enc);
      if (!pat.empty())
        for (size_t i = 0; i < (size_t)sz; i++)
          dst[i] = pat[i % pat.size()];
    } else {
      const uint8_t* p = nullptr;
      size_t plen = 0;
      if (extractByteView(a[1], p, plen) && plen > 0)
        for (size_t i = 0; i < (size_t)sz; i++)
          dst[i] = p[i % plen];
    }
  }
  return fromPtr(TAG_TYPED, b);
}

JSVal natBufferConcat(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_ARR))
    rt->throwTypeError("Buffer.concat expects an Array of Buffers");
  JSArray* list = asPtr<JSArray>(a[0]);
  size_t total = 0;
  if (n > 1 && a[1] != JS_UNDEF) {
    total = (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[1]));
  } else {
    for (u32 i = 0; i < list->len; i++) {
      const uint8_t* p = nullptr;
      size_t len = 0;
      if (!extractByteView(rt->arrGetAt(list, i), p, len))
        rt->throwTypeError("Buffer.concat elements must be Buffer or Uint8Array");
      total += len;
    }
  }
  JSTypedArray* out = rt->newBuffer((u32)total);
  size_t off = 0;
  for (u32 i = 0; i < list->len && off < total; i++) {
    const uint8_t* p = nullptr;
    size_t len = 0;
    if (!extractByteView(rt->arrGetAt(list, i), p, len))
      rt->throwTypeError("Buffer.concat elements must be Buffer or Uint8Array");
    size_t cp = std::min(len, total - off);
    if (cp)
      memcpy((uint8_t*)out->data + off, p, cp);
    off += cp;
  }
  return fromPtr(TAG_TYPED, out);
}

JSVal natBufferByteLength(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return fromNum(0.0);
  if (isTag(a[0], TAG_STR)) {
    std::string enc = (n > 1 && a[1] != JS_UNDEF) ? rt->toString(a[1]) : "utf8";
    return fromNum((double)decodeBytes(strView(asPtr<JSString>(a[0])), enc).size());
  }
  const uint8_t* p = nullptr;
  size_t len = 0;
  if (extractByteView(a[0], p, len))
    return fromNum((double)len);
  rt->throwTypeError("Buffer.byteLength requires a string or Buffer/TypedArray/ArrayBuffer");
}

[[gnu::noinline, gnu::cold]] JSVal natBufWrite(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* b = requireBuffer(rt, th);
  if (n == 0)
    return fromNum(0.0);
  std::string str = rt->toString(a[0]);
  int64_t off = 0, maxLen = b->len;
  std::string enc = "utf8";
  if (n == 2) {
    if (isTag(a[1], TAG_STR))
      enc = rt->toString(a[1]);
    else if (a[1] != JS_UNDEF)
      off = (int64_t)toNumber(a[1]);
  } else if (n == 3) {
    if (a[1] != JS_UNDEF)
      off = (int64_t)toNumber(a[1]);
    if (isTag(a[2], TAG_STR))
      enc = rt->toString(a[2]);
    else if (a[2] != JS_UNDEF)
      maxLen = (int64_t)toNumber(a[2]);
  } else if (n >= 4) {
    if (a[1] != JS_UNDEF)
      off = (int64_t)toNumber(a[1]);
    if (a[2] != JS_UNDEF)
      maxLen = (int64_t)toNumber(a[2]);
    if (a[3] != JS_UNDEF)
      enc = rt->toString(a[3]);
  }
  if (off < 0 || off > (int64_t)b->len)
    rt->throwRangeError("Offset out of range in Buffer.prototype.write");
  auto bytes = decodeBytes(str, enc);
  size_t avail = (size_t)std::max<int64_t>(0, std::min<int64_t>((int64_t)b->len - off, maxLen));
  size_t w = std::min(bytes.size(), avail);
  if (w)
    memcpy((uint8_t*)b->data + off, bytes.data(), w);
  return fromNum((double)w);
}

JSVal natBufCompare(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* b = requireBuffer(rt, th);
  const uint8_t* p2 = nullptr;
  size_t l2 = 0;
  if (n == 0 || !extractByteView(a[0], p2, l2))
    rt->throwTypeError("Buffer.prototype.compare requires a Buffer or Uint8Array");
  int64_t tStart = (n > 1 && a[1] != JS_UNDEF) ? clampIdx(idxFromNum(toNumber(a[1])), (int64_t)l2) : 0;
  int64_t tEnd = (n > 2 && a[2] != JS_UNDEF) ? clampIdx(idxFromNum(toNumber(a[2])), (int64_t)l2) : (int64_t)l2;
  int64_t sStart = (n > 3 && a[3] != JS_UNDEF) ? clampIdx(idxFromNum(toNumber(a[3])), b->len) : 0;
  int64_t sEnd = (n > 4 && a[4] != JS_UNDEF) ? clampIdx(idxFromNum(toNumber(a[4])), b->len) : (int64_t)b->len;
  size_t slen = sEnd > sStart ? (size_t)(sEnd - sStart) : 0;
  size_t tlen = tEnd > tStart ? (size_t)(tEnd - tStart) : 0;
  return fromNum((double)cmpBytesLex((const uint8_t*)b->data + sStart, slen, p2 + tStart, tlen));
}

JSVal natBufCopy(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSTypedArray* src = requireBuffer(rt, th);
  if (n == 0 || !isTag(a[0], TAG_TYPED) || asPtr<JSTypedArray>(a[0])->kind != TA_U8)
    rt->throwTypeError("Buffer.prototype.copy requires a Buffer or Uint8Array target");
  JSTypedArray* dst = asPtr<JSTypedArray>(a[0]);
  int64_t tStart = (n > 1 && a[1] != JS_UNDEF) ? std::max<int64_t>(0, idxFromNum(toNumber(a[1]))) : 0;
  int64_t sStart = (n > 2 && a[2] != JS_UNDEF) ? std::max<int64_t>(0, idxFromNum(toNumber(a[2]))) : 0;
  int64_t sEnd = (n > 3 && a[3] != JS_UNDEF) ? std::min<int64_t>(src->len, std::max<int64_t>(0, idxFromNum(toNumber(a[3])))) : (int64_t)src->len;
  if (tStart >= (int64_t)dst->len || sStart >= sEnd)
    return fromNum(0.0);
  size_t cnt = (size_t)std::min<int64_t>(sEnd - sStart, (int64_t)dst->len - tStart);
  if (cnt)
    memmove((uint8_t*)dst->data + tStart, (const uint8_t*)src->data + sStart, cnt);
  return fromNum((double)cnt);
}

JSVal natBufToJSON(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSTypedArray* b = requireBuffer(rt, th);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSArray* d = rt->newArray(b->len);
  JSVal roots[2] = {fromPtr(TAG_OBJ, o), fromPtr(TAG_ARR, d)};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  const uint8_t* p = (const uint8_t*)b->data;
  for (u32 i = 0; i < b->len; i++)
    d->data[i] = fromNum((double)p[i]);
  rt->setObjProp(o, rt->internProp("type"), fromPtr(TAG_STR, rt->newString("Buffer")));
  rt->setObjProp(o, rt->internProp("data"), roots[1]);
  rt->gcTop = gf.prev;
  return roots[0];
}

// --- Node.js path module (POSIX) ---

std::string posixNormalizeStr(std::string_view p, bool allowAboveRoot) {
  std::string res;
  int lastSegLen = 0, lastSlash = -1, dots = 0;
  char code = 0;
  for (size_t i = 0; i <= p.size(); i++) {
    if (i < p.size())
      code = p[i];
    else if (code == '/')
      break;
    else
      code = '/';
    if (code == '/') {
      if (lastSlash == (int)i - 1 || dots == 1) {
        // noop
      } else if (dots == 2) {
        if (res.size() < 2 || lastSegLen != 2 || res[res.size() - 1] != '.' || res[res.size() - 2] != '.') {
          if (res.size() > 2) {
            size_t ls = res.rfind('/');
            if (ls == std::string::npos) {
              res.clear();
              lastSegLen = 0;
            } else {
              res.resize(ls);
              size_t ls2 = res.rfind('/');
              lastSegLen = (ls2 == std::string::npos) ? (int)res.size() : (int)(res.size() - 1 - ls2);
            }
            lastSlash = (int)i;
            dots = 0;
            continue;
          } else if (!res.empty()) {
            res.clear();
            lastSegLen = 0;
            lastSlash = (int)i;
            dots = 0;
            continue;
          }
        }
        if (allowAboveRoot) {
          if (!res.empty())
            res += "/..";
          else
            res = "..";
          lastSegLen = 2;
        }
      } else {
        if (!res.empty())
          res.push_back('/');
        res.append(p.data() + lastSlash + 1, i - (size_t)(lastSlash + 1));
        lastSegLen = (int)i - lastSlash - 1;
      }
      lastSlash = (int)i;
      dots = 0;
    } else if (code == '.' && dots != -1) {
      dots++;
    } else {
      dots = -1;
    }
  }
  return res;
}

std::string posixNormalize(std::string_view p) {
  if (p.empty())
    return ".";
  bool abs = (p[0] == '/');
  bool trail = (p.back() == '/');
  std::string s = posixNormalizeStr(p, !abs);
  if (s.empty()) {
    if (abs)
      return "/";
    return trail ? "./" : ".";
  }
  if (trail)
    s.push_back('/');
  return abs ? ("/" + s) : s;
}

std::string posixResolveVec(const std::vector<std::string>& parts) {
  std::string resolved;
  bool resolvedAbs = false;
  for (int i = (int)parts.size() - 1; i >= -1 && !resolvedAbs; i--) {
    std::string p;
    if (i >= 0) {
      p = parts[(size_t)i];
    } else {
      std::error_code ec;
      p = std::filesystem::current_path(ec).string();
    }
    if (p.empty())
      continue;
    resolved = resolved.empty() ? p : (p + "/" + resolved);
    resolvedAbs = (!p.empty() && p[0] == '/');
  }
  resolved = posixNormalizeStr(resolved, !resolvedAbs);
  if (resolvedAbs)
    return "/" + resolved;
  return resolved.empty() ? "." : resolved;
}

std::string posixDirname(std::string_view p) {
  if (p.empty())
    return ".";
  bool hasRoot = (p[0] == '/');
  int end = -1;
  bool matchedSlash = true;
  for (int i = (int)p.size() - 1; i >= 1; i--) {
    if (p[(size_t)i] == '/') {
      if (!matchedSlash) {
        end = i;
        break;
      }
    } else {
      matchedSlash = false;
    }
  }
  if (end == -1)
    return hasRoot ? "/" : ".";
  if (hasRoot && end == 1)
    return "//";
  return std::string(p.substr(0, (size_t)end));
}

std::string posixBasename(std::string_view p, std::string_view ext) {
  int start = 0, end = -1;
  bool matchedSlash = true;
  for (int i = (int)p.size() - 1; i >= 0; i--) {
    if (p[(size_t)i] == '/') {
      if (!matchedSlash) {
        start = i + 1;
        break;
      }
    } else if (end == -1) {
      matchedSlash = false;
      end = i + 1;
    }
  }
  if (end == -1)
    return "";
  std::string base(p.substr((size_t)start, (size_t)(end - start)));
  if (!ext.empty() && base.size() >= ext.size() && base.compare(base.size() - ext.size(), ext.size(), ext) == 0)
    base.resize(base.size() - ext.size());
  return base;
}

std::string posixExtname(std::string_view p) {
  int startDot = -1, startPart = 0, end = -1, preDotState = 0;
  bool matchedSlash = true;
  for (int i = (int)p.size() - 1; i >= 0; i--) {
    char c = p[(size_t)i];
    if (c == '/') {
      if (!matchedSlash) {
        startPart = i + 1;
        break;
      }
      continue;
    }
    if (end == -1) {
      matchedSlash = false;
      end = i + 1;
    }
    if (c == '.') {
      if (startDot == -1)
        startDot = i;
      else if (preDotState != 1)
        preDotState = 1;
    } else if (startDot != -1) {
      preDotState = -1;
    }
  }
  if (startDot == -1 || end == -1 || preDotState == 0 ||
      (preDotState == 1 && startDot == end - 1 && startDot == startPart + 1))
    return "";
  return std::string(p.substr((size_t)startDot, (size_t)(end - startDot)));
}

JSVal natPathJoin(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string joined;
  for (u32 i = 0; i < n; i++) {
    if (!isTag(a[i], TAG_STR))
      rt->throwTypeError("path.join arguments must be strings");
    std::string_view sv = strView(asPtr<JSString>(a[i]));
    if (sv.empty())
      continue;
    if (!joined.empty())
      joined.push_back('/');
    joined.append(sv);
  }
  return fromPtr(TAG_STR, rt->newString(joined.empty() ? "." : posixNormalize(joined)));
}

JSVal natPathRelative(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isTag(a[0], TAG_STR) || !isTag(a[1], TAG_STR))
    rt->throwTypeError("path.relative requires two strings");
  std::string from = posixResolveVec({std::string(strView(asPtr<JSString>(a[0])))});
  std::string to = posixResolveVec({std::string(strView(asPtr<JSString>(a[1])))});
  if (from == to)
    return fromPtr(TAG_STR, rt->newString(""));
  auto splitSegs = [](const std::string& s) {
    std::vector<std::string> v;
    size_t i = 0;
    while (i < s.size()) {
      while (i < s.size() && s[i] == '/')
        i++;
      size_t j = i;
      while (j < s.size() && s[j] != '/')
        j++;
      if (j > i)
        v.push_back(s.substr(i, j - i));
      i = j;
    }
    return v;
  };
  auto fs = splitSegs(from), ts = splitSegs(to);
  size_t common = 0;
  while (common < fs.size() && common < ts.size() && fs[common] == ts[common])
    common++;
  std::string out;
  for (size_t i = common; i < fs.size(); i++) {
    if (!out.empty())
      out.push_back('/');
    out += "..";
  }
  for (size_t i = common; i < ts.size(); i++) {
    if (!out.empty())
      out.push_back('/');
    out += ts[i];
  }
  return fromPtr(TAG_STR, rt->newString(out));
}

JSVal natPathParse(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    rt->throwTypeError("path.parse requires a string");
  std::string_view p = strView(asPtr<JSString>(a[0]));
  std::string root = (!p.empty() && p[0] == '/') ? "/" : "";
  std::string base = posixBasename(p, "");
  std::string ext = posixExtname(p);
  std::string name = base.size() >= ext.size() ? base.substr(0, base.size() - ext.size()) : base;
  std::string dir;
  if (!p.empty()) {
    std::string d = posixDirname(p);
    if (d == "." && p.find('/') == std::string_view::npos)
      dir = "";
    else
      dir = d;
  }
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("root"), fromPtr(TAG_STR, rt->newString(root)));
  rt->setObjProp(o, rt->internProp("dir"), fromPtr(TAG_STR, rt->newString(dir)));
  rt->setObjProp(o, rt->internProp("base"), fromPtr(TAG_STR, rt->newString(base)));
  rt->setObjProp(o, rt->internProp("ext"), fromPtr(TAG_STR, rt->newString(ext)));
  rt->setObjProp(o, rt->internProp("name"), fromPtr(TAG_STR, rt->newString(name)));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natPathFormat(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_OBJ))
    rt->throwTypeError("path.format requires an object");
  JSObject* o = asPtr<JSObject>(a[0]);
  auto getS = [&](const char* k) -> std::string {
    JSVal v = rt->getObjProp(o, rt->internProp(k));
    return isNullish(v) ? "" : rt->toString(v);
  };
  std::string dir = getS("dir"), root = getS("root"), base = getS("base"), name = getS("name"), ext = getS("ext");
  if (dir.empty())
    dir = root;
  if (base.empty()) {
    if (!ext.empty() && ext[0] != '.')
      base = name + "." + ext;
    else
      base = name + ext;
  }
  if (dir.empty())
    return fromPtr(TAG_STR, rt->newString(base));
  if (dir == root)
    return fromPtr(TAG_STR, rt->newString(dir + base));
  return fromPtr(TAG_STR, rt->newString(dir + "/" + base));
}

// --- Node.js fs & fs/promises ---

JSVal natFsReadFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.readFileSync requires a path");
  std::string p = rt->toString(a[0]);
  FILE* fp = std::fopen(p.c_str(), "rb");
  if (!fp) {
    JSVal err = rt->newErrorObj("Error", "ENOENT: no such file or directory, open '" + p + "'");
    rt->setObjProp(asPtr<JSObject>(err), rt->internProp("code"), fromPtr(TAG_STR, rt->newString("ENOENT")));
    rt->throwVal(err);
  }
  std::vector<uint8_t> data;
  uint8_t buf[16384];
  while (size_t nr = std::fread(buf, 1, sizeof(buf), fp))
    data.insert(data.end(), buf, buf + nr);
  std::fclose(fp);
  std::string enc = fsOptEncoding(rt, a, n, 1);
  if (!enc.empty())
    return fromPtr(TAG_STR, rt->newString(encodeBytes(data.data(), data.size(), enc)));
  JSTypedArray* b = rt->newBuffer((u32)data.size());
  if (!data.empty())
    memcpy(b->data, data.data(), data.size());
  return fromPtr(TAG_TYPED, b);
}

JSVal fsWriteImpl(JSRuntime* rt, const JSVal* a, u32 n, const char* mode) {
  if (n < 2)
    rt->throwTypeError("fs write requires path and data");
  std::string p = rt->toString(a[0]);
  FILE* fp = std::fopen(p.c_str(), mode);
  if (!fp)
    rt->throwVal(rt->newErrorObj("Error", "Cannot open file for writing: '" + p + "'"));
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  std::vector<uint8_t> tmp;
  if (!extractByteView(a[1], ptr, len)) {
    std::string enc = fsOptEncoding(rt, a, n, 2);
    tmp = decodeBytes(rt->toString(a[1]), enc.empty() ? "utf8" : enc);
    ptr = tmp.data();
    len = tmp.size();
  }
  if (len)
    std::fwrite(ptr, 1, len, fp);
  std::fclose(fp);
  return JS_UNDEF;
}

JSVal natFsStatSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.statSync requires a path");
  std::string p = rt->toString(a[0]);
  struct stat st{};
  if (::stat(p.c_str(), &st) != 0) {
    JSVal err = rt->newErrorObj("Error", "ENOENT: no such file or directory, stat '" + p + "'");
    rt->setObjProp(asPtr<JSObject>(err), rt->internProp("code"), fromPtr(TAG_STR, rt->newString("ENOENT")));
    rt->throwVal(err);
  }
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  double mtimeMs = (double)st.st_mtim.tv_sec * 1000.0 + (double)st.st_mtim.tv_nsec / 1e6;
  double atimeMs = (double)st.st_atim.tv_sec * 1000.0 + (double)st.st_atim.tv_nsec / 1e6;
  double ctimeMs = (double)st.st_ctim.tv_sec * 1000.0 + (double)st.st_ctim.tv_nsec / 1e6;
  rt->setObjProp(o, rt->internProp("size"), fromNum((double)st.st_size));
  rt->setObjProp(o, rt->internProp("mode"), fromNum((double)st.st_mode));
  rt->setObjProp(o, rt->internProp("mtimeMs"), fromNum(mtimeMs));
  rt->setObjProp(o, rt->internProp("atimeMs"), fromNum(atimeMs));
  rt->setObjProp(o, rt->internProp("ctimeMs"), fromNum(ctimeMs));
  rt->setObjProp(o, rt->internProp("isFile"), fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISREG(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->setObjProp(o, rt->internProp("isDirectory"), fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISDIR(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->setObjProp(o, rt->internProp("isSymbolicLink"), fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISLNK(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natFsReaddirSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.readdirSync requires a path");
  std::string p = rt->toString(a[0]);
  std::error_code ec;
  std::vector<std::string> names;
  for (const auto& ent : std::filesystem::directory_iterator(p, ec))
    names.push_back(ent.path().filename().string());
  if (ec)
    rt->throwVal(rt->newErrorObj("Error", "readdir failed for '" + p + "': " + ec.message()));
  JSArray* out = rt->newArray((u32)names.size());
  JSVal ov = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  for (u32 i = 0; i < (u32)names.size(); i++)
    out->data[i] = fromPtr(TAG_STR, rt->newString(names[i]));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natFsMkdirSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.mkdirSync requires a path");
  std::string p = rt->toString(a[0]);
  bool recursive = (n > 1 && isTag(a[1], TAG_OBJ) &&
                    isTruthy(rt->getObjProp(asPtr<JSObject>(a[1]), rt->internProp("recursive"))));
  std::error_code ec;
  if (recursive)
    std::filesystem::create_directories(p, ec);
  else if (!std::filesystem::create_directory(p, ec) && !ec)
    rt->throwVal(rt->newErrorObj("Error", "EEXIST: file already exists, mkdir '" + p + "'"));
  if (ec)
    rt->throwVal(rt->newErrorObj("Error", "mkdir failed for '" + p + "': " + ec.message()));
  return JS_UNDEF;
}

JSVal natFsRmSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.rmSync requires a path");
  std::string p = rt->toString(a[0]);
  bool recursive = false, force = false;
  if (n > 1 && isTag(a[1], TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(a[1]);
    recursive = isTruthy(rt->getObjProp(o, rt->internProp("recursive")));
    force = isTruthy(rt->getObjProp(o, rt->internProp("force")));
  }
  std::error_code ec;
  if (force && !std::filesystem::exists(p, ec))
    return JS_UNDEF;
  if (recursive)
    std::filesystem::remove_all(p, ec);
  else if (!std::filesystem::remove(p, ec) && !ec && !force)
    rt->throwVal(rt->newErrorObj("Error", "ENOENT: no such file or directory, rm '" + p + "'"));
  if (ec && !force)
    rt->throwVal(rt->newErrorObj("Error", "rm failed for '" + p + "': " + ec.message()));
  return JS_UNDEF;
}

JSVal wrapFsPromise(JSRuntime* rt, JSNativeFn syncFn, const JSVal* a, u32 n) {
  JSObject* p = rt->newPromise();
  JSVal pv = fromPtr(TAG_OBJ, p);
  GcFrame gf{rt->gcTop, &pv, 1};
  rt->gcTop = &gf;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    JSVal r = syncFn(rt, JS_UNDEF, a, n);
    rt->errTop = ef.prev;
    rt->resolvePromise(p, r);
  } else {
    rt->errTop = ef.prev;
    rt->rejectPromise(p, rt->thrownVal);
  }
  rt->gcTop = gf.prev;
  return pv;
}

// --- Global objects, see JSRuntime::globalTargetObj() ---

// `obj` becomes a proxy, what it was goes to the target
void JSRuntime::makeGlobalObject(JSVal obj, u32 scope) {
  GcFrame gf{gcTop, &obj, 1};
  gcTop = &gf;
  JSObject *const t = newObject(0, nullptr), *const o = asPtr<JSObject>(obj);
  static constexpr u32 kOfGc = GC_LIVE | GC_MARK | GC_PIN;
  t->shapeId = std::exchange(o->shapeId, proxyShapeId);
  t->cap = std::exchange(o->cap, (u32)INLINE_SLOTS);
  std::copy(std::begin(o->inlineSlots), std::end(o->inlineSlots), t->inlineSlots);
  t->slots = o->slots == o->inlineSlots ? t->inlineSlots : o->slots;
  o->slots = o->inlineSlots;
  t->proto = std::exchange(o->proto, nullptr);
  t->flags |= o->flags & ~kOfGc;
  t->nativeKind = std::exchange(o->nativeKind, (u8)NK_NONE);
  t->nativeData = std::exchange(o->nativeData, nullptr);
  if (t->flags & OBJ_PACKED)
    t->nativeData = t->inlineSlots;
  o->flags &= kOfGc;
  ObjSlabPool::markSlow(t);
  const auto move = [&](auto& table) {
    if (auto node = table.extract(o)) {
      node.key() = t;
      table.insert(std::move(node));
    }
  };
  move(accessors);
  move(ownPropOrder);
  move(propMeta);
  move(exoticProtos);
  move(protoRootShapes);
  o->flags |= OBJ_PROXY;
  attachNative<JSProxy, NK_PROXY>(o, JSProxy{fromPtr(TAG_OBJ, t)})->globalOf = scope;
  wbObj(o);
  bumpObjMetaEpoch();
  if (t->flags & OBJ_PROTO)
    invalidateAllJit("global object that is a prototype");
  gcTop = gf.prev;
}

// Writes an own data property of the target past its attributes and the prototypes
void JSRuntime::setTargetOwn(JSObject* t, u32 pid, JSVal val, PropMeta meta) {
  static constexpr u32 kRules = OBJ_HAS_META | OBJ_KEPT_META | OBJ_FROZEN | OBJ_SEALED | OBJ_NONEXT;
  const u32 rules = t->flags & kRules;
  JSObject* const proto = std::exchange(t->proto, nullptr);
  t->flags &= ~kRules;
  setObjProp(t, pid, val);
  t->proto = proto;
  t->flags |= rules;
  if (meta.writable && meta.enumerable && meta.configurable && !(rules & (OBJ_HAS_META | OBJ_KEPT_META)))
    return;
  setObjSlowFlags(t, meta.writable && meta.enumerable ? OBJ_KEPT_META : OBJ_HAS_META);
  propMeta[t][pid] = meta;
}

// After a change of the property in the target
void JSRuntime::globalFromTarget(u32 scope, u32 pid) {
  const u32 gid = globalIdOf(scope, pid);
  if (gid == UINT32_MAX || globalLexical[gid] || (scope < scriptScopes.size() && scriptScopes[scope].unmade.count(pid)))
    return;
  JSObject* const t = globalTargetObj(scope);
  JSVal v = JS_UNDEF;
  const bool data = !objHasOwnAcc(t, pid) && objGetOwn(t, pid, v);
  if (!data || !isPropWritable(t, pid)) {
    if (globals[gid] != JS_TDZ && !(data && globalIsConst[gid]))
      clearGlobalSlot(gid);
    return;
  }
  if (globals[gid] == JS_TDZ) {  // new: nothing relies on the old value
    if (isTag(v, TAG_TYPED))
      taEpoch++;
    if (!globalConst[gid])
      globalConst[gid] = 2;
    globals[gid] = v;
  } else if (globals[gid] != v) {
    storeGlobalSlot(gid, v);
  }
  globalIsConst[gid] = 0;
  globalNonEnum[gid] = !isPropEnumerable(t, pid);
  globalNonConfig[gid] = !isPropConfigurable(t, pid);
  if (isHeapVal(v))
    setObjProp(t, pid, JS_UNDEF);
}

bool JSRuntime::globalSet(u32 scope, u32 pid, JSVal val, JSVal receiver) {
  JSVal roots[3] = {scriptScopeObj(scope), val, receiver};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  findGlobal(scope, pid);
  const u32 gid = globalIdOf(scope, pid);
  bool ok = true;
  if (receiver != roots[0]) {  // an object that inherits from the global object
    ok = ordinarySet(this, roots[0], propKeyToVal(pid), val, receiver);
  } else if (globalIsProp(gid)) {
    ok = !globalIsConst[gid];
    if (ok)
      storeGlobalSlot(gid, val);
  } else {
    JSObject* const t = globalTargetObj(scope);
    if (scope < scriptScopes.size() && isPropWritable(t, pid))
      scriptScopes[scope].unmade.erase(pid);
    bool rule = objHasOwnAcc(t, pid);
    if (!rule && !objHasOwn(t, pid))
      for (const JSObject* p = t; p && !rule; p = p->proto)
        rule = (p->flags & (OBJ_PROXY | OBJ_NATIVE | OBJ_EXOTIC_PROTO)) || (p != t && objHasOwnAny(p, pid));
    ok = setObjPropBool(t, pid, val, nullptr, rule ? receiver : 0);
    if (!rule)  // else the receiver, which is this object, was asked to define it
      globalFromTarget(scope, pid);
  }
  gcTop = gf.prev;
  return ok;
}

JSVal JSRuntime::globalOwnKeys(u32 scope) {
  JSVal roots[3] = {JS_UNDEF, fromPtr(TAG_OBJ, globalTargetObj(scope)), JS_UNDEF};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  JSArray* const out = newArray(0);
  roots[0] = fromPtr(TAG_ARR, out);
  for (u32 gid = 0; !scope && gid < globals.size(); gid++)  // those that only the slots have
    if (!globalScope[gid] && globalIsProp(gid))
      if (const u32 pid = internProp(globalNames[gid]); !isHiddenProp(pid) && !objHasOwn(asPtr<JSObject>(roots[1]), pid))
        arrAppend(out, propKeyToVal(pid));
  roots[2] = natReflectOwnKeys(this, JS_UNDEF, &roots[1], 1);
  for (u32 i = 0; i < asPtr<JSArray>(roots[2])->len; i++)
    arrAppend(out, asPtr<JSArray>(roots[2])->data[i]);
  gcTop = gf.prev;
  return roots[0];
}

bool JSRuntime::loadGlobalFallback(u32 gid, JSVal& out) {
  if (gid >= globalNames.size())
    return false;
  const u32 scope = globalScope[gid], pid = internProp(globalNames[gid]);
  checkGlobalInit(gid);
  JSVal roots[2] = {scriptScopeObj(scope), JS_UNDEF};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  const bool has = globalHas(scope, pid);
  if (has)
    roots[1] = globalGet(scope, pid, roots[0]);
  const bool found = has || (scope && hostMissingGlobal && hostMissingGlobal(this, roots[0], propKeyToVal(pid), roots[1]));
  gcTop = gf.prev;
  out = roots[1];
  return found;
}

// ECMA-262 9.1.1.4.15 and 9.1.1.4.17, CanDeclareGlobalVar and CreateGlobalVarBinding
void JSRuntime::declareGlobalVar(u32 gid, bool stays, bool make) {
  if (globals[gid] != JS_TDZ || globalLexical[gid] || hasGlobalTargetProp(gid))
    return;
  const JSVal target = fromPtr(TAG_OBJ, globalTargetObj(globalScope[gid]));
  if (natObjectIsExtensible(this, JS_UNDEF, &target, 1) != JS_TRUE)
    throwTypeError("Cannot add property " + globalNames[gid] + ", object is not extensible");
  if (!make)
    return;
  setTargetOwn(asPtr<JSObject>(target), internProp(globalNames[gid]), JS_UNDEF, {true, true, !stays});
  globals[gid] = JS_UNDEF;
  globalNonEnum[gid] = globalIsConst[gid] = 0;
  globalNonConfig[gid] = stays;
}

// 9.1.1.4.16
bool JSRuntime::canDeclareGlobalFn(u32 gid) {
  if (globalLexical[gid])
    return false;
  const u32 scope = globalScope[gid], pid = internProp(globalNames[gid]);
  findGlobal(scope, pid);
  JSObject* const t = globalTargetObj(scope);
  if (!globalIsProp(gid) && !hasGlobalTargetProp(gid)) {
    const JSVal target = fromPtr(TAG_OBJ, t);
    return natObjectIsExtensible(this, JS_UNDEF, &target, 1) == JS_TRUE;
  }
  if (!globalIsFixed(gid))
    return true;
  globalToTarget(scope, pid);
  const bool ok = !objHasOwnAcc(t, pid) && isPropWritable(t, pid) && isPropEnumerable(t, pid);
  globalFromTarget(scope, pid);
  return ok;
}

// 9.1.1.4.18 CreateGlobalFunctionBinding, without the function
void JSRuntime::declareGlobalFn(u32 gid, bool stays, bool make) {
  if (!canDeclareGlobalFn(gid)) {
    if (globalLexical[gid])
      throwSyntaxError("Identifier '" + globalNames[gid] + "' has already been declared");
    throwTypeError(globalIsFixed(gid) ? "Identifier '" + globalNames[gid] + "' has already been declared" : "Cannot add property " + globalNames[gid] + ", object is not extensible");
  }
  if (!make)
    return;
  if (!globalIsProp(gid) && !hasGlobalTargetProp(gid))
    return declareGlobalVar(gid, stays, true);
  const u32 scope = globalScope[gid], pid = internProp(globalNames[gid]);
  if (scope < scriptScopes.size())
    scriptScopes[scope].unmade.erase(pid);
  globalToTarget(scope, pid);
  JSObject* const t = globalTargetObj(scope);
  if (isPropConfigurable(t, pid)) {
    if (objHasOwnAcc(t, pid))
      delProp(fromPtr(TAG_OBJ, t), pid);
    setTargetOwn(t, pid, JS_UNDEF, {true, true, !stays});
  }
  globalFromTarget(scope, pid);
}

// --- Node.js process global ---

JSVal natEnvOwnKeys(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSArray* out = rt->newArray(0);
  JSVal ov = fromPtr(TAG_ARR, out);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (environ) {
    for (char** ep = environ; *ep; ep++) {
      std::string_view entry(*ep);
      size_t eq = entry.find('=');
      std::string_view k = (eq == std::string_view::npos) ? entry : entry.substr(0, eq);
      rt->arrAppend(out, fromPtr(TAG_STR, rt->newString(k)));
    }
  }
  rt->gcTop = gf.prev;
  return ov;
}

JSVal procWriteStream(JSRuntime* rt, FILE* fp, const JSVal* a, u32 n) {
  if (n > 0) {
    const uint8_t* p = nullptr;
    size_t len = 0;
    if (extractByteView(a[0], p, len)) {
      if (len)
        std::fwrite(p, 1, len, fp);
    } else {
      std::string s = rt->toString(a[0]);
      if (!s.empty())
        std::fwrite(s.data(), 1, s.size(), fp);
    }
    std::fflush(fp);
  }
  return JS_TRUE;
}

JSVal natProcNextTick(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("process.nextTick requires a function");
  Microtask mt;
  mt.kind = JOB_CALL_ARGS;
  mt.fn = cb;
  mt.alsSnap = rt->alsContext;
  for (u32 i = 1; i < n; i++)
    mt.addArg(a[i]);
  rt->nextTicks.push_back(std::move(mt));
  return JS_UNDEF;
}

// --- Node.js EventEmitter & Web Event / CustomEvent / EventTarget / AbortController / AbortSignal ---

JSVal eeAddImpl(JSRuntime* rt, JSVal th, const JSVal* a, u32 n, bool once) {
  auto* ee = ensureEventEmitter(rt, th);
  if (n < 2 || !rt->isCallable(a[1]))
    rt->throwTypeError("Listener must be a function");
  JSVal ev = a[0];
  for (auto& kv : ee->events)
    if (jsSameValueZero(kv.first, ev)) {
      kv.second.push_back({a[1], once});
      JSRuntime::wbObj(asPtr<JSObject>(th));
      return th;
    }
  ee->events.push_back({ev, {{a[1], once}}});
  JSRuntime::wbObj(asPtr<JSObject>(th));
  return th;
}

JSVal natEeOff(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ee = ensureEventEmitter(rt, th);
  if (n < 2)
    return th;
  for (auto it = ee->events.begin(); it != ee->events.end(); ++it) {
    if (!jsSameValueZero(it->first, a[0]))
      continue;
    auto& ls = it->second;
    for (size_t i = ls.size(); i-- > 0;)
      if (ls[i].fn == a[1]) {
        ls.erase(ls.begin() + (ptrdiff_t)i);
        break;
      }
    if (ls.empty())
      ee->events.erase(it);
    break;
  }
  return th;
}

JSVal natEeEmit(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_FALSE;
  auto* ee = ensureEventEmitter(rt, th);
  std::vector<JSVal> toCall;
  for (auto it = ee->events.begin(); it != ee->events.end(); ++it) {
    if (!jsSameValueZero(it->first, a[0]))
      continue;
    auto& ls = it->second;
    size_t w = 0;
    for (size_t i = 0; i < ls.size(); i++) {
      toCall.push_back(ls[i].fn);
      if (!ls[i].once) {
        if (w != i)
          ls[w] = ls[i];
        w++;
      }
    }
    ls.resize(w);
    if (ls.empty())
      ee->events.erase(it);
    break;
  }
  if (toCall.empty())
    return JS_FALSE;
  std::vector<JSVal> roots = {th};
  roots.insert(roots.end(), toCall.begin(), toCall.end());
  for (u32 i = 1; i < n; i++)
    roots.push_back(a[i]);
  GcFrame gf{rt->gcTop, roots.data(), roots.size()};
  rt->gcTop = &gf;
  for (JSVal fn : toCall)
    rt->call(fn, th, n > 1 ? a + 1 : nullptr, n > 1 ? n - 1 : 0);
  rt->gcTop = gf.prev;
  return JS_TRUE;
}

JSVal natEeRemoveAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto* ee = ensureEventEmitter(rt, th);
  if (n == 0 || a[0] == JS_UNDEF) {
    ee->events.clear();
  } else {
    for (auto it = ee->events.begin(); it != ee->events.end(); ++it)
      if (jsSameValueZero(it->first, a[0])) {
        ee->events.erase(it);
        break;
      }
  }
  return th;
}

// Web Event, CustomEvent, EventTarget, AbortController, AbortSignal
JSVal natEventCtor(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("Event requires a type argument");
  JSObject* o = isTag(th, TAG_OBJ) ? asPtr<JSObject>(th) : rt->newObject(0, rt->eventProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  bool bubbles = false, cancelable = false, composed = false;
  if (n > 1 && isTag(a[1], TAG_OBJ)) {
    JSObject* opt = asPtr<JSObject>(a[1]);
    bubbles = isTruthy(rt->getObjProp(opt, rt->internProp("bubbles")));
    cancelable = isTruthy(rt->getObjProp(opt, rt->internProp("cancelable")));
    composed = isTruthy(rt->getObjProp(opt, rt->internProp("composed")));
  }
  rt->setObjProp(o, rt->internProp("type"), fromPtr(TAG_STR, rt->newString(rt->toString(a[0]))));
  rt->setObjProp(o, rt->internProp("bubbles"), bubbles ? JS_TRUE : JS_FALSE);
  rt->setObjProp(o, rt->internProp("cancelable"), cancelable ? JS_TRUE : JS_FALSE);
  rt->setObjProp(o, rt->internProp("composed"), composed ? JS_TRUE : JS_FALSE);
  rt->setObjProp(o, rt->internProp("defaultPrevented"), JS_FALSE);
  rt->setObjProp(o, rt->internProp("target"), JS_NULL);
  rt->setObjProp(o, rt->internProp("currentTarget"), JS_NULL);
  rt->setObjProp(o, rt->internProp("timeStamp"), fromNum(vmNowMs() - rt->startTimeMs));
  rt->setObjProp(o, rt->internProp("__stopImm"), JS_FALSE);
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natEtAddListener(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n < 2 || !isObjectLike(a[1]))
    return JS_UNDEF;
  auto* et = getEventTarget(rt, th, true);
  if (!et)
    return JS_UNDEF;
  std::string type = rt->toString(a[0]);
  bool once = (n > 2 && isTag(a[2], TAG_OBJ) &&
               isTruthy(rt->getObjProp(asPtr<JSObject>(a[2]), rt->internProp("once"))));
  auto& vec = et->listeners[type];
  for (const auto& l : vec)
    if (l.fn == a[1])
      return JS_UNDEF;
  vec.push_back({a[1], once});
  JSRuntime::wbObj(asPtr<JSObject>(th));
  return JS_UNDEF;
}

JSVal natEtRemoveListener(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n < 2)
    return JS_UNDEF;
  auto* et = getEventTarget(rt, th, false);
  if (!et)
    return JS_UNDEF;
  auto it = et->listeners.find(rt->toString(a[0]));
  if (it != et->listeners.end()) {
    auto& vec = it->second;
    for (size_t i = 0; i < vec.size(); i++)
      if (vec[i].fn == a[1]) {
        vec.erase(vec.begin() + (ptrdiff_t)i);
        break;
      }
  }
  return JS_UNDEF;
}

JSVal natEtDispatchEvent(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_OBJ))
    rt->throwTypeError("dispatchEvent requires an Event");
  auto* et = getEventTarget(rt, th, true);
  JSObject* evObj = asPtr<JSObject>(a[0]);
  std::string type = rt->toString(rt->getObjProp(evObj, rt->internProp("type")));
  rt->setObjProp(evObj, rt->internProp("target"), th);
  rt->setObjProp(evObj, rt->internProp("currentTarget"), th);
  std::vector<JSVal> toCall;
  if (et) {
    auto it = et->listeners.find(type);
    if (it != et->listeners.end()) {
      auto& vec = it->second;
      size_t w = 0;
      for (size_t i = 0; i < vec.size(); i++) {
        toCall.push_back(vec[i].fn);
        if (!vec[i].once) {
          if (w != i)
            vec[w] = vec[i];
          w++;
        }
      }
      vec.resize(w);
    }
  }
  std::vector<JSVal> roots = {th, a[0]};
  roots.insert(roots.end(), toCall.begin(), toCall.end());
  GcFrame gf{rt->gcTop, roots.data(), roots.size()};
  rt->gcTop = &gf;
  u32 stopPid = rt->internProp("__stopImm");
  for (JSVal fn : toCall) {
    if (isTruthy(rt->getObjProp(evObj, stopPid)))
      break;
    if (rt->isCallable(fn))
      rt->call(fn, th, &a[0], 1);
    else
      rt->call(rt->getProp(fn, rt->internProp("handleEvent")), fn, &a[0], 1);
  }
  bool prevented = isTruthy(rt->getObjProp(evObj, rt->internProp("defaultPrevented")));
  rt->gcTop = gf.prev;
  return prevented ? JS_FALSE : JS_TRUE;
}

void triggerAbortSignal(JSRuntime* rt, JSObject* sigObj, bool hasReason, JSVal reason) {
  auto* as = asNative<JSAbortSignal, NK_ABORT_SIGNAL>(sigObj);
  if (!as || as->aborted)
    return;
  JSVal roots[2] = {fromPtr(TAG_OBJ, sigObj), reason};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  if (!hasReason)
    roots[1] = makeDomError(rt, "AbortError", "This operation was aborted");
  // All that depend on it are aborted before the first handler runs
  std::vector<JSVal> sigs;
  auto abort = [&](JSObject* o) {
    auto* s = asNative<JSAbortSignal, NK_ABORT_SIGNAL>(o);
    if (!s || s->aborted)
      return;
    s->aborted = true;
    s->reason = roots[1];
    JSRuntime::wbObjVal(o, s->reason);
    sigs.push_back(fromPtr(TAG_OBJ, o));
  };
  abort(sigObj);
  for (size_t i = 0; i < sigs.size(); i++)
    for (JSObject* dep : std::exchange(asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(sigs[i])->dependents, {}))
      abort(dep);
  GcFrame all{rt->gcTop, sigs.data(), sigs.size()};
  rt->gcTop = &all;
  for (JSVal sv : sigs) {
    JSVal evName = fromPtr(TAG_STR, rt->newString("abort"));
    JSVal ev = natEventCtor(rt, JS_UNDEF, &evName, 1);
    GcFrame evf{rt->gcTop, &ev, 1};
    rt->gcTop = &evf;
    const JSVal handler = asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(sv)->onabort;
    if (rt->isCallable(handler))
      rt->call(handler, sv, &ev, 1);
    natEtDispatchEvent(rt, sv, &ev, 1);
    rt->gcTop = evf.prev;
  }
  rt->gcTop = gf.prev;
}

JSVal natAbortSignalTimeout(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  double ms = n > 0 ? toNumber(a[0]) : 0.0;
  if (!std::isfinite(ms) || ms < 0.0)
    rt->throwTypeError("AbortSignal.timeout requires a non-negative finite number");
  JSObject* sig = rt->newObject(0, rt->abortSignalProto);
  auto* as = attachNative<JSAbortSignal, NK_ABORT_SIGNAL>(sig);
  as->onabort = JS_NULL;
  JSVal sv = fromPtr(TAG_OBJ, sig);
  GcFrame gf{rt->gcTop, &sv, 1};
  rt->gcTop = &gf;
  JSClosure* cb = rt->newClosure(nullptr, natAbortTimeoutCb, 1);
  cb->upvals[0] = rt->newUpval(sv);
  JSTimer tm;
  tm.id = rt->nextTimerId++;
  tm.seq = rt->nextTimerSeq++;
  tm.fireAtMs = vmNowMs() + ms;
  tm.fn = fromPtr(TAG_FUNC, cb);
  rt->pushTimer(std::move(tm));
  rt->gcTop = gf.prev;
  return sv;
}

[[gnu::noinline, gnu::cold]] JSVal natAbortSignalAny(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("AbortSignal.any requires an iterable of AbortSignals");
  OnFrame<std::vector<JSVal>> items(rt, rt->iterableToVec(a[0]));
  GcFrame gf{rt->gcTop, items.data(), items.size()};
  rt->gcTop = &gf;
  std::vector<JSObject*> srcSigs;
  srcSigs.reserve(items.size());
  for (JSVal v : items) {
    if (!asNativeVal<JSAbortSignal, NK_ABORT_SIGNAL>(v))
      rt->throwTypeError("AbortSignal.any elements must be AbortSignal instances");
    srcSigs.push_back(asPtr<JSObject>(v));
  }
  JSObject* outSig = rt->newObject(0, rt->abortSignalProto);
  auto* outAs = attachNative<JSAbortSignal, NK_ABORT_SIGNAL>(outSig);
  outAs->onabort = JS_NULL;
  for (JSObject* s : srcSigs) {
    auto* sa = asNative<JSAbortSignal, NK_ABORT_SIGNAL>(s);
    if (sa->aborted) {
      outAs->aborted = true;
      outAs->reason = sa->reason;
      rt->gcTop = gf.prev;
      return fromPtr(TAG_OBJ, outSig);
    }
  }
  for (JSObject* s : srcSigs) {
    asNative<JSAbortSignal, NK_ABORT_SIGNAL>(s)->dependents.push_back(outSig);
    JSRuntime::wbObj(s);
  }
  rt->gcTop = gf.prev;
  return fromPtr(TAG_OBJ, outSig);
}

// --- Crypto Builtins (backed by shared vm_crypto.h) ---

void appendCryptoData(JSRuntime* rt, std::vector<uint8_t>& dst, const JSVal* a, u32 n) {
  if (n == 0)
    return;
  const uint8_t* p = nullptr;
  size_t len = 0;
  if (extractByteView(a[0], p, len)) {
    dst.insert(dst.end(), p, p + len);
  } else {
    std::string enc = (n > 1 && a[1] != JS_UNDEF) ? rt->toString(a[1]) : "utf8";
    auto b = decodeBytes(rt->toString(a[0]), enc);
    dst.insert(dst.end(), b.begin(), b.end());
  }
}

[[gnu::noinline, gnu::cold]] JSVal natCryptoGetSubtle(JSRuntime* rt, JSVal, const JSVal*, u32) {
  return rt->getWebCryptoSubtle();
}

JSVal natCryptoCreateHmac(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->hashProtosReady)
    rt->initHashProtos();
  if (n < 2)
    rt->throwTypeError("crypto.createHmac requires algorithm and key");
  int alg = vmParseHashAlg(rt->toString(a[0]));
  if (alg < 0)
    rt->throwVal(rt->newErrorObj("Error", "Digest method not supported: " + rt->toString(a[0])));
  std::vector<uint8_t> key;
  appendCryptoData(rt, key, a + 1, 1);
  JSObject* o = rt->newObject(0, rt->hmacProto);
  attachNative<JSHmac, NK_HMAC>(o, JSHmac{(u8)alg, false, std::move(key), {}});
  return fromPtr(TAG_OBJ, o);
}

// --- Node.js os (lazily initialized on require('os')) ---

const char* hostArchStr() {
#if defined(__x86_64__) || defined(_M_X64)
  return "x64";
#elif defined(__aarch64__)
  return "arm64";
#elif defined(__riscv) && __riscv_xlen == 64
  return "riscv64";
#elif defined(__riscv) && __riscv_xlen == 32
  return "riscv32";
#elif defined(__powerpc64__)
  return "ppc64";
#elif defined(__powerpc__)
  return "ppc";
#elif defined(__hppa__)
  return "hppa";
#elif defined(__i386__)
  return "ia32";
#elif defined(__arm__)
  return "arm";
#elif defined(__mips__) && defined(__LP64__)
  return "mips64";
#elif defined(__mips__)
  return "mips";
#elif defined(__sparc__) && (defined(__arch64__) || defined(__sparcv9))
  return "sparc64";
#elif defined(__sparc__)
  return "sparc";
#elif defined(__alpha__)
  return "alpha";
#elif defined(__ia64__)
  return "ia64";
#else
  return "unknown";
#endif
}

JSVal natOsCpus(JSRuntime* rt, JSVal, const JSVal*, u32) {
  long ncpu = ::sysconf(_SC_NPROCESSORS_ONLN);
  if (ncpu < 1)
    ncpu = (long)std::max(1u, std::thread::hardware_concurrency());
  std::string model = "unknown";
  double speed = 0.0;
#ifdef __linux__
  if (FILE* f = std::fopen("/proc/cpuinfo", "rb")) {
    char line[512];
    while (std::fgets(line, sizeof(line), f)) {
      std::string_view sv(line);
      if (model == "unknown" && sv.compare(0, 10, "model name") == 0) {
        size_t col = sv.find(':');
        if (col != std::string_view::npos) {
          std::string_view v = sv.substr(col + 1);
          while (!v.empty() && (v.front() == ' ' || v.front() == '\t'))
            v.remove_prefix(1);
          while (!v.empty() && (v.back() == '\n' || v.back() == '\r' || v.back() == ' '))
            v.remove_suffix(1);
          if (!v.empty())
            model = std::string(v);
        }
      } else if (speed == 0.0 && sv.compare(0, 7, "cpu MHz") == 0) {
        size_t col = sv.find(':');
        if (col != std::string_view::npos)
          speed = std::strtod(line + col + 1, nullptr);
      }
    }
    std::fclose(f);
  }
#endif
  JSArray* arr = rt->newArray((u32)ncpu);
  JSVal av = fromPtr(TAG_ARR, arr);
  GcFrame gf{rt->gcTop, &av, 1};
  rt->gcTop = &gf;
  u32 pModel = rt->internProp("model"), pSpeed = rt->internProp("speed"), pTimes = rt->internProp("times");
  u32 pUser = rt->internProp("user"), pNice = rt->internProp("nice"), pSys = rt->internProp("sys");
  u32 pIdle = rt->internProp("idle"), pIrq = rt->internProp("irq");
  for (long i = 0; i < ncpu; i++) {
    JSObject* co = rt->newObject(0, rt->objProto);
    JSObject* to = rt->newObject(0, rt->objProto);
    JSVal r2[2] = {fromPtr(TAG_OBJ, co), fromPtr(TAG_OBJ, to)};
    GcFrame gf2{rt->gcTop, r2, 2};
    rt->gcTop = &gf2;
    rt->setObjProp(to, pUser, fromNum(0.0));
    rt->setObjProp(to, pNice, fromNum(0.0));
    rt->setObjProp(to, pSys, fromNum(0.0));
    rt->setObjProp(to, pIdle, fromNum(0.0));
    rt->setObjProp(to, pIrq, fromNum(0.0));
    rt->setObjProp(co, pModel, fromPtr(TAG_STR, rt->newString(model)));
    rt->setObjProp(co, pSpeed, fromNum(std::floor(speed)));
    rt->setObjProp(co, pTimes, fromPtr(TAG_OBJ, to));
    arr->data[(u32)i] = fromPtr(TAG_OBJ, co);
    rt->gcTop = gf2.prev;
  }
  rt->gcTop = gf.prev;
  return av;
}

// --- Node.js child_process (POSIX pipe/fork/execvp) ---

const char* signalToName(int sig) {
  switch (sig) {
  case SIGHUP: return "SIGHUP";
  case SIGINT: return "SIGINT";
  case SIGQUIT: return "SIGQUIT";
  case SIGKILL: return "SIGKILL";
  case SIGTERM: return "SIGTERM";
  case SIGPIPE: return "SIGPIPE";
  case SIGABRT: return "SIGABRT";
  case SIGSEGV: return "SIGSEGV";
  default: return "SIGTERM";
  }
}

SubprocResult runPosixSubproc(const std::vector<std::string>& argv, const std::string& cwd,
                                     const std::string* inputData) {
  SubprocResult res;
  int inP[2] = {-1, -1}, outP[2] = {-1, -1}, errP[2] = {-1, -1}, execP[2] = {-1, -1};
  if (::pipe(outP) != 0 || ::pipe(errP) != 0 || ::pipe(execP) != 0 || (inputData && ::pipe(inP) != 0)) {
    res.spawnErrno = errno;
    for (int fd : {inP[0], inP[1], outP[0], outP[1], errP[0], errP[1], execP[0], execP[1]})
      if (fd >= 0)
        ::close(fd);
    return res;
  }
  ::fcntl(execP[1], F_SETFD, FD_CLOEXEC);
  pid_t pid = ::fork();
  if (pid < 0) {
    res.spawnErrno = errno;
    for (int fd : {inP[0], inP[1], outP[0], outP[1], errP[0], errP[1], execP[0], execP[1]})
      if (fd >= 0)
        ::close(fd);
    return res;
  }
  if (pid == 0) {
    ::signal(SIGPIPE, SIG_DFL);
    if (inputData) {
      ::dup2(inP[0], 0);
      ::close(inP[0]);
      ::close(inP[1]);
    }
    ::dup2(outP[1], 1);
    ::dup2(errP[1], 2);
    ::close(outP[0]);
    ::close(outP[1]);
    ::close(errP[0]);
    ::close(errP[1]);
    ::close(execP[0]);
    if (!cwd.empty() && ::chdir(cwd.c_str()) != 0) {
      int e = errno;
      (void)::write(execP[1], &e, sizeof(e));
      ::_exit(127);
    }
    std::vector<char*> cargv;
    cargv.reserve(argv.size() + 1);
    for (const auto& s : argv)
      cargv.push_back(const_cast<char*>(s.c_str()));
    cargv.push_back(nullptr);
    ::execvp(cargv[0], cargv.data());
    int e = errno;
    (void)::write(execP[1], &e, sizeof(e));
    ::_exit(127);
  }
  res.pid = (int)pid;
  if (inputData)
    ::close(inP[0]);
  ::close(outP[1]);
  ::close(errP[1]);
  ::close(execP[1]);

  if (inputData) {
    size_t off = 0;
    while (off < inputData->size()) {
      ssize_t nw = ::write(inP[1], inputData->data() + off, inputData->size() - off);
      if (nw < 0) {
        if (errno == EINTR)
          continue;
        break;
      }
      off += (size_t)nw;
    }
    ::close(inP[1]);
  }
  ::fcntl(outP[0], F_SETFL, O_NONBLOCK);
  ::fcntl(errP[0], F_SETFL, O_NONBLOCK);
  bool outOpen = true, errOpen = true;
  char buf[8192];
  while (outOpen || errOpen) {
    struct pollfd pfds[2];
    nfds_t nf = 0;
    int outIdx = -1, errIdx = -1;
    if (outOpen) {
      outIdx = (int)nf;
      pfds[nf++] = {outP[0], POLLIN, 0};
    }
    if (errOpen) {
      errIdx = (int)nf;
      pfds[nf++] = {errP[0], POLLIN, 0};
    }
    int pr = ::poll(pfds, nf, -1);
    if (pr < 0) {
      if (errno == EINTR)
        continue;
      break;
    }
    if (outIdx >= 0 && (pfds[outIdx].revents & (POLLIN | POLLHUP | POLLERR))) {
      for (;;) {
        ssize_t nr = ::read(outP[0], buf, sizeof(buf));
        if (nr > 0)
          res.stdoutData.append(buf, (size_t)nr);
        else if (nr == 0) {
          outOpen = false;
          break;
        } else {
          if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            outOpen = false;
          break;
        }
      }
    }
    if (errIdx >= 0 && (pfds[errIdx].revents & (POLLIN | POLLHUP | POLLERR))) {
      for (;;) {
        ssize_t nr = ::read(errP[0], buf, sizeof(buf));
        if (nr > 0)
          res.stderrData.append(buf, (size_t)nr);
        else if (nr == 0) {
          errOpen = false;
          break;
        } else {
          if (errno != EAGAIN && errno != EWOULDBLOCK && errno != EINTR)
            errOpen = false;
          break;
        }
      }
    }
  }
  ::close(outP[0]);
  ::close(errP[0]);
  int childErr = 0;
  if (::read(execP[0], &childErr, sizeof(childErr)) == sizeof(childErr))
    res.spawnErrno = childErr;
  ::close(execP[0]);

  int wstatus = 0;
  while (::waitpid(pid, &wstatus, 0) < 0 && errno == EINTR) {
  }
  if (res.spawnErrno == 0) {
    if (WIFEXITED(wstatus)) {
      res.hasStatus = true;
      res.status = WEXITSTATUS(wstatus);
    } else if (WIFSIGNALED(wstatus)) {
      res.signalName = signalToName(WTERMSIG(wstatus));
    }
  }
  return res;
}

void parseCpOpts(JSRuntime* rt, JSVal optsV, std::string& cwd, std::string& encoding, bool& useShell,
                        bool& hasInput, std::string& inputData) {
  if (!isTag(optsV, TAG_OBJ))
    return;
  JSObject* o = asPtr<JSObject>(optsV);
  JSVal cv = rt->getObjProp(o, rt->internProp("cwd"));
  if (!isNullish(cv))
    cwd = rt->toString(cv);
  JSVal ev = rt->getObjProp(o, rt->internProp("encoding"));
  if (!isNullish(ev))
    encoding = rt->toString(ev);
  JSVal sv = rt->getObjProp(o, rt->internProp("shell"));
  if (isTruthy(sv))
    useShell = true;
  JSVal iv = rt->getObjProp(o, rt->internProp("input"));
  if (!isNullish(iv)) {
    hasInput = true;
    const uint8_t* p = nullptr;
    size_t len = 0;
    if (extractByteView(iv, p, len))
      inputData.assign((const char*)p, len);
    else
      inputData = rt->toString(iv);
  }
}

JSVal natCpExecSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("execSync requires a command string");
  std::string cmd = rt->toString(a[0]);
  std::string cwd, encoding, inputData;
  bool useShell = true, hasInput = false;
  if (n > 1)
    parseCpOpts(rt, a[1], cwd, encoding, useShell, hasInput, inputData);
  SubprocResult r = runPosixSubproc({"/bin/sh", "-c", cmd}, cwd, hasInput ? &inputData : nullptr);
  if (r.spawnErrno != 0 || !r.hasStatus || r.status != 0) {
    JSVal err = rt->newErrorObj("Error", "Command failed: " + cmd + (r.stderrData.empty() ? "" : ("\n" + r.stderrData)));
    GcFrame gf{rt->gcTop, &err, 1};
    rt->gcTop = &gf;
    JSObject* eo = asPtr<JSObject>(err);
    rt->setObjProp(eo, rt->internProp("status"), r.hasStatus ? fromNum((double)r.status) : JS_NULL);
    rt->setObjProp(eo, rt->internProp("signal"), r.signalName.empty() ? JS_NULL : fromPtr(TAG_STR, rt->newString(r.signalName)));
    rt->setObjProp(eo, rt->internProp("stdout"), cpEncodeOut(rt, r.stdoutData, encoding));
    rt->setObjProp(eo, rt->internProp("stderr"), cpEncodeOut(rt, r.stderrData, encoding));
    rt->setObjProp(eo, rt->internProp("pid"), fromNum((double)r.pid));
    rt->gcTop = gf.prev;
    rt->throwVal(err);
  }
  return cpEncodeOut(rt, r.stdoutData, encoding);
}

JSVal natCpExecFileSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("execFileSync requires a file path");
  std::string file = rt->toString(a[0]);
  std::vector<std::string> argv = {file};
  u32 optIdx = 1;
  if (n > 1 && isTag(a[1], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(a[1]);
    for (u32 i = 0; i < arr->len; i++)
      argv.push_back(rt->toString(rt->arrGetAt(arr, i)));
    optIdx = 2;
  }
  std::string cwd, encoding, inputData;
  bool useShell = false, hasInput = false;
  if (n > optIdx)
    parseCpOpts(rt, a[optIdx], cwd, encoding, useShell, hasInput, inputData);
  if (useShell) {
    std::string cmd = file;
    for (size_t i = 1; i < argv.size(); i++)
      cmd += " " + argv[i];
    argv = {"/bin/sh", "-c", cmd};
  }
  SubprocResult r = runPosixSubproc(argv, cwd, hasInput ? &inputData : nullptr);
  if (r.spawnErrno != 0 || !r.hasStatus || r.status != 0) {
    JSVal err = rt->newErrorObj("Error", r.spawnErrno ? (std::string("spawnSync ") + file + " " + std::strerror(r.spawnErrno))
                                                      : ("Command failed: " + file));
    GcFrame gf{rt->gcTop, &err, 1};
    rt->gcTop = &gf;
    JSObject* eo = asPtr<JSObject>(err);
    rt->setObjProp(eo, rt->internProp("status"), r.hasStatus ? fromNum((double)r.status) : JS_NULL);
    rt->setObjProp(eo, rt->internProp("stdout"), cpEncodeOut(rt, r.stdoutData, encoding));
    rt->setObjProp(eo, rt->internProp("stderr"), cpEncodeOut(rt, r.stderrData, encoding));
    rt->gcTop = gf.prev;
    rt->throwVal(err);
  }
  return cpEncodeOut(rt, r.stdoutData, encoding);
}

JSVal natCpSpawnSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("spawnSync requires a command");
  std::string file = rt->toString(a[0]);
  std::vector<std::string> argv = {file};
  u32 optIdx = 1;
  if (n > 1 && isTag(a[1], TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(a[1]);
    for (u32 i = 0; i < arr->len; i++)
      argv.push_back(rt->toString(rt->arrGetAt(arr, i)));
    optIdx = 2;
  }
  std::string cwd, encoding, inputData;
  bool useShell = false, hasInput = false;
  if (n > optIdx)
    parseCpOpts(rt, a[optIdx], cwd, encoding, useShell, hasInput, inputData);
  if (useShell) {
    std::string cmd = file;
    for (size_t i = 1; i < argv.size(); i++)
      cmd += " " + argv[i];
    argv = {"/bin/sh", "-c", cmd};
  }
  SubprocResult r = runPosixSubproc(argv, cwd, hasInput ? &inputData : nullptr);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  JSVal so = cpEncodeOut(rt, r.stdoutData, encoding);
  JSVal se = cpEncodeOut(rt, r.stderrData, encoding);
  JSArray* outArr = rt->newArray(3);
  outArr->data[0] = JS_NULL;
  outArr->data[1] = so;
  outArr->data[2] = se;
  rt->setObjProp(o, rt->internProp("pid"), fromNum((double)r.pid));
  rt->setObjProp(o, rt->internProp("output"), fromPtr(TAG_ARR, outArr));
  rt->setObjProp(o, rt->internProp("stdout"), so);
  rt->setObjProp(o, rt->internProp("stderr"), se);
  rt->setObjProp(o, rt->internProp("status"), r.hasStatus ? fromNum((double)r.status) : JS_NULL);
  rt->setObjProp(o, rt->internProp("signal"), r.signalName.empty() ? JS_NULL : fromPtr(TAG_STR, rt->newString(r.signalName)));
  if (r.spawnErrno != 0) {
    JSVal err = rt->newErrorObj("Error", std::string("spawnSync ") + file + " " + std::strerror(r.spawnErrno));
    if (r.spawnErrno == ENOENT)
      rt->setObjProp(asPtr<JSObject>(err), rt->internProp("code"), fromPtr(TAG_STR, rt->newString("ENOENT")));
    rt->setObjProp(o, rt->internProp("error"), err);
  } else {
    rt->setObjProp(o, rt->internProp("error"), JS_UNDEF);
  }
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natCpAsyncRunTick(JSRuntime* rt, JSVal, const JSVal*, u32) {
  JSClosure* cl = rt->curNativeCl;
  JSVal cpObj = cl->upvals[0]->val;
  JSVal reqArgs = cl->upvals[1]->val;
  JSVal cb = cl->upvals[2]->val;
  JSVal isExecV = cl->upvals[3]->val;
  JSArray* ra = asPtr<JSArray>(reqArgs);
  JSVal resV = natCpSpawnSync(rt, JS_UNDEF, ra->data, ra->len);
  JSVal roots[3] = {cpObj, resV, cb};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  JSObject* ro = asPtr<JSObject>(resV);
  JSVal pid = rt->getObjProp(ro, rt->internProp("pid"));
  JSVal status = rt->getObjProp(ro, rt->internProp("status"));
  JSVal sig = rt->getObjProp(ro, rt->internProp("signal"));
  JSVal so = rt->getObjProp(ro, rt->internProp("stdout"));
  JSVal se = rt->getObjProp(ro, rt->internProp("stderr"));
  JSVal err = rt->getObjProp(ro, rt->internProp("error"));
  rt->setObjProp(asPtr<JSObject>(cpObj), rt->internProp("pid"), pid);
  rt->setObjProp(asPtr<JSObject>(cpObj), rt->internProp("exitCode"), status);
  JSVal emitFn = rt->getProp(cpObj, rt->internProp("emit"));
  JSVal outEe = rt->getProp(cpObj, rt->internProp("stdout"));
  JSVal errEe = rt->getProp(cpObj, rt->internProp("stderr"));
  if (err != JS_UNDEF) {
    JSVal ea[2] = {fromPtr(TAG_STR, rt->newString("error")), err};
    rt->call(emitFn, cpObj, ea, 2);
  } else {
    auto emitStream = [&](JSVal ee, JSVal data) {
      bool nonEmpty = (isTag(data, TAG_TYPED) && asPtr<JSTypedArray>(data)->len > 0) ||
                      (isTag(data, TAG_STR) && asPtr<JSString>(data)->len > 0);
      if (nonEmpty) {
        JSVal da[2] = {fromPtr(TAG_STR, rt->newString("data")), data};
        rt->call(emitFn, ee, da, 2);
      }
      JSVal ea[1] = {fromPtr(TAG_STR, rt->newString("end"))};
      rt->call(emitFn, ee, ea, 1);
    };
    emitStream(outEe, so);
    emitStream(errEe, se);
    JSVal exA[3] = {fromPtr(TAG_STR, rt->newString("exit")), status, sig};
    rt->call(emitFn, cpObj, exA, 3);
    JSVal clA[3] = {fromPtr(TAG_STR, rt->newString("close")), status, sig};
    rt->call(emitFn, cpObj, clA, 3);
  }
  if (isTag(cb, TAG_FUNC)) {
    JSVal cbErr = err;
    if (cbErr == JS_UNDEF && (status == JS_NULL || (isNum(status) && asNum(status) != 0.0))) {
      cbErr = rt->newErrorObj("Error", "Command failed");
      rt->setObjProp(asPtr<JSObject>(cbErr), rt->internProp("code"), status);
    }
    JSVal ca[3] = {cbErr == JS_UNDEF ? JS_NULL : cbErr, so, se};
    if (isExecV == JS_TRUE) {
      if (isTag(ca[1], TAG_TYPED)) {
        JSTypedArray* b = asPtr<JSTypedArray>(ca[1]);
        ca[1] = fromPtr(TAG_STR, rt->newStringRaw((const char*)b->data, b->len));
      }
      if (isTag(ca[2], TAG_TYPED)) {
        JSTypedArray* b = asPtr<JSTypedArray>(ca[2]);
        ca[2] = fromPtr(TAG_STR, rt->newStringRaw((const char*)b->data, b->len));
      }
    }
    rt->call(cb, JS_UNDEF, ca, 3);
  }
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

JSVal makeAsyncChildProc(JSRuntime* rt, const std::vector<JSVal>& spawnArgs, JSVal cb, bool isExec) {
  JSVal roots[5] = {JS_UNDEF, JS_UNDEF, JS_UNDEF, JS_UNDEF, cb};
  GcFrame gf{rt->gcTop, roots, 5};
  rt->gcTop = &gf;
  GcFrame gfSp{rt->gcTop, const_cast<JSVal*>(spawnArgs.data()), spawnArgs.size()};
  if (!spawnArgs.empty())
    rt->gcTop = &gfSp;
  JSVal cpObj = natEventEmitterCtor(rt, JS_UNDEF, nullptr, 0);
  roots[0] = cpObj;
  JSVal outEe = natEventEmitterCtor(rt, JS_UNDEF, nullptr, 0);
  roots[1] = outEe;
  JSVal errEe = natEventEmitterCtor(rt, JS_UNDEF, nullptr, 0);
  roots[2] = errEe;
  JSArray* sa = rt->newArray((u32)spawnArgs.size());
  roots[3] = fromPtr(TAG_ARR, sa);
  for (u32 i = 0; i < (u32)spawnArgs.size(); i++)
    sa->data[i] = spawnArgs[i];
  rt->setObjProp(asPtr<JSObject>(cpObj), rt->internProp("stdout"), outEe);
  rt->setObjProp(asPtr<JSObject>(cpObj), rt->internProp("stderr"), errEe);
  rt->setObjProp(asPtr<JSObject>(cpObj), rt->internProp("pid"), fromNum(0.0));
  rt->setObjProp(asPtr<JSObject>(cpObj), rt->internProp("killed"), JS_FALSE);
  JSClosure* tick = rt->newClosure(nullptr, natCpAsyncRunTick, 4);
  tick->upvals[0] = rt->newUpval(cpObj);
  tick->upvals[1] = rt->newUpval(roots[3]);
  tick->upvals[2] = rt->newUpval(cb);
  tick->upvals[3] = rt->newUpval(isExec ? JS_TRUE : JS_FALSE);
  JSTimer tm;
  tm.id = rt->nextTimerId++;
  tm.seq = rt->nextTimerSeq++;
  tm.fireAtMs = vmNowMs();
  tm.fn = fromPtr(TAG_FUNC, tick);
  rt->pushTimer(std::move(tm));
  rt->gcTop = gf.prev;
  return cpObj;
}

JSVal natCpExec(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("exec requires a command string");
  JSVal opts = JS_UNDEF, cb = JS_UNDEF;
  if (n >= 2 && isTag(a[1], TAG_FUNC))
    cb = a[1];
  else {
    if (n >= 2)
      opts = a[1];
    if (n >= 3 && isTag(a[2], TAG_FUNC))
      cb = a[2];
  }
  JSObject* so = rt->newObject(0, rt->objProto);
  if (isTag(opts, TAG_OBJ)) {
    JSObject* src = asPtr<JSObject>(opts);
    for (u32 pid : rt->objOwnKeys(src)) {
      JSVal sv = JS_UNDEF;
      if (rt->objGetOwn(src, pid, sv))
        rt->setObjProp(so, pid, sv);
    }
  }
  rt->setObjProp(so, rt->internProp("shell"), JS_TRUE);
  return makeAsyncChildProc(rt, {a[0], fromPtr(TAG_OBJ, so)}, cb, true);
}

// --- Low-Level POSIX TCP Primitives (for node:net, node:http, Web fetch) ---

const char* errnoToCode(int e) {
  switch (e) {
  case EPERM: return "EPERM";
  case EACCES: return "EACCES";
  case ECONNREFUSED: return "ECONNREFUSED";
  case ECONNRESET: return "ECONNRESET";
  case EPIPE: return "EPIPE";
  case ETIMEDOUT: return "ETIMEDOUT";
  case EADDRINUSE: return "EADDRINUSE";
  case ENETUNREACH: return "ENETUNREACH";
  case EHOSTUNREACH: return "EHOSTUNREACH";
  default: return "EIO";
  }
}

JSVal natTcpListen(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int port = n > 0 ? toInt32(a[0]) : 0;
  std::string host = (n > 1 && !isNullish(a[1])) ? rt->toString(a[1]) : "127.0.0.1";
  int fd = ::socket(AF_INET, SOCK_STREAM, 0);
  if (fd < 0)
    return makeTcpErrObj(rt, "socket", errno);
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  struct sockaddr_in addr{};
  addr.sin_family = AF_INET;
  addr.sin_port = htons((uint16_t)port);
  if (host.empty() || host == "0.0.0.0" || host == "::")
    addr.sin_addr.s_addr = INADDR_ANY;
  else if (host == "localhost")
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  else if (::inet_pton(AF_INET, host.c_str(), &addr.sin_addr) != 1)
    addr.sin_addr.s_addr = htonl(INADDR_LOOPBACK);
  if (::bind(fd, (struct sockaddr*)&addr, sizeof(addr)) != 0) {
    int e = errno;
    ::close(fd);
    return makeTcpErrObj(rt, "bind", e);
  }
  if (::listen(fd, 64) != 0) {
    int e = errno;
    ::close(fd);
    return makeTcpErrObj(rt, "listen", e);
  }
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
  struct sockaddr_in bound{};
  socklen_t blen = sizeof(bound);
  ::getsockname(fd, (struct sockaddr*)&bound, &blen);
  char ipBuf[INET_ADDRSTRLEN] = "127.0.0.1";
  ::inet_ntop(AF_INET, &bound.sin_addr, ipBuf, sizeof(ipBuf));
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("fd"), fromNum((double)fd));
  rt->setObjProp(o, rt->internProp("port"), fromNum((double)ntohs(bound.sin_port)));
  rt->setObjProp(o, rt->internProp("address"), fromPtr(TAG_STR, rt->newString(ipBuf)));
  rt->setObjProp(o, rt->internProp("family"), fromPtr(TAG_STR, rt->newString("IPv4")));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natTcpAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int sfd = n > 0 ? toInt32(a[0]) : -1;
  struct sockaddr_in peer{};
  socklen_t plen = sizeof(peer);
  int cfd = ::accept(sfd, (struct sockaddr*)&peer, &plen);
  if (cfd < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return JS_NULL;
    return makeTcpErrObj(rt, "accept", errno);
  }
  ::fcntl(cfd, F_SETFL, O_NONBLOCK);
  char ipBuf[INET_ADDRSTRLEN] = "";
  ::inet_ntop(AF_INET, &peer.sin_addr, ipBuf, sizeof(ipBuf));
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("fd"), fromNum((double)cfd));
  rt->setObjProp(o, rt->internProp("remoteAddress"), fromPtr(TAG_STR, rt->newString(ipBuf)));
  rt->setObjProp(o, rt->internProp("remotePort"), fromNum((double)ntohs(peer.sin_port)));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natTcpConnect(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int port = n > 0 ? toInt32(a[0]) : 80;
  std::string host = (n > 1 && !isNullish(a[1])) ? rt->toString(a[1]) : "127.0.0.1";
  int timeoutMs = (n > 2 && !isNullish(a[2])) ? toInt32(a[2]) : 5000;
  struct addrinfo hints{}, *res = nullptr;
  hints.ai_family = AF_INET;
  hints.ai_socktype = SOCK_STREAM;
  std::string portStr = std::to_string(port);
  int gai = ::getaddrinfo(host.c_str(), portStr.c_str(), &hints, &res);
  if (gai != 0 || !res) {
    JSObject* o = rt->newObject(0, rt->objProto);
    JSVal ov = fromPtr(TAG_OBJ, o);
    GcFrame gf{rt->gcTop, &ov, 1};
    rt->gcTop = &gf;
    rt->setObjProp(o, rt->internProp("error"), fromPtr(TAG_STR, rt->newString(std::string("getaddrinfo ENOTFOUND ") + host)));
    rt->setObjProp(o, rt->internProp("code"), fromPtr(TAG_STR, rt->newString("ENOTFOUND")));
    rt->gcTop = gf.prev;
    return ov;
  }
  int fd = ::socket(res->ai_family, res->ai_socktype, res->ai_protocol);
  if (fd < 0) {
    int e = errno;
    ::freeaddrinfo(res);
    return makeTcpErrObj(rt, "socket", e);
  }
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
  int rc = ::connect(fd, res->ai_addr, res->ai_addrlen);
  if (rc < 0 && errno != EINPROGRESS) {
    int e = errno;
    ::close(fd);
    ::freeaddrinfo(res);
    return makeTcpErrObj(rt, "connect", e);
  }
  if (rc < 0) {
    struct pollfd pfd{fd, POLLOUT, 0};
    int pr = ::poll(&pfd, 1, timeoutMs);
    if (pr <= 0) {
      int e = (pr == 0) ? ETIMEDOUT : errno;
      ::close(fd);
      ::freeaddrinfo(res);
      return makeTcpErrObj(rt, "connect", e);
    }
    int soErr = 0;
    socklen_t slen = sizeof(soErr);
    ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &slen);
    if (soErr != 0) {
      ::close(fd);
      ::freeaddrinfo(res);
      return makeTcpErrObj(rt, "connect", soErr);
    }
  }
  char ipBuf[INET_ADDRSTRLEN] = "";
  if (res->ai_family == AF_INET)
    ::inet_ntop(AF_INET, &((struct sockaddr_in*)res->ai_addr)->sin_addr, ipBuf, sizeof(ipBuf));
  ::freeaddrinfo(res);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("fd"), fromNum((double)fd));
  rt->setObjProp(o, rt->internProp("remoteAddress"), fromPtr(TAG_STR, rt->newString(ipBuf)));
  rt->setObjProp(o, rt->internProp("remotePort"), fromNum((double)port));
  rt->gcTop = gf.prev;
  return ov;
}

JSVal natTcpSend(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    return fromNum(0.0);
  int fd = toInt32(a[0]);
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  std::string tmp;
  if (!extractByteView(a[1], ptr, len)) {
    tmp = rt->toString(a[1]);
    ptr = (const uint8_t*)tmp.data();
    len = tmp.size();
  }
  size_t sent = 0;
  while (sent < len) {
    ssize_t nw = ::send(fd, ptr + sent, len - sent, MSG_NOSIGNAL);
    if (nw > 0)
      sent += (size_t)nw;
    else if (nw < 0 && errno == EINTR)
      continue;
    else if (nw < 0 && (errno == EAGAIN || errno == EWOULDBLOCK)) {
      struct pollfd pfd{fd, POLLOUT, 0};
      if (::poll(&pfd, 1, 1000) <= 0)
        break;
    } else
      return makeTcpErrObj(rt, "send", errno);
  }
  return fromNum((double)sent);
}

JSVal natTcpRecv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : -1;
  int maxB = (n > 1 && !isNullish(a[1])) ? std::max(1, toInt32(a[1])) : 65536;
  int waitMs = (n > 2 && !isNullish(a[2])) ? toInt32(a[2]) : 0;
  if (waitMs > 0) {
    struct pollfd pfd{fd, POLLIN, 0};
    int pr = ::poll(&pfd, 1, waitMs);
    if (pr == 0)
      return JS_NULL;
    if (pr < 0)
      return makeTcpErrObj(rt, "poll", errno);
  }
  std::vector<uint8_t> buf((size_t)maxB);
  ssize_t nr = ::recv(fd, buf.data(), buf.size(), 0);
  if (nr < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return JS_NULL;
    return makeTcpErrObj(rt, "recv", errno);
  }
  JSTypedArray* b = rt->newBuffer((u32)nr);
  if (nr > 0)
    memcpy(b->data, buf.data(), (size_t)nr);
  return fromPtr(TAG_TYPED, b);
}
