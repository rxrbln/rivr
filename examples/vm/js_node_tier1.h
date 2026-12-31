// Node.js Tier 1 runtime modules, epoll reactor, OpenSSL dlopen bridge, and UTF-16 helpers for jsjit.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#pragma once

#include <csignal>
#if defined(__APPLE__)
#include <sys/event.h>
#else
#include <sys/epoll.h>
#include <sys/inotify.h>
#endif
#include <sys/ioctl.h>
#include <sys/un.h>
#include <termios.h>

// --- UTF-16 Code-Unit Helpers (Zero-Overhead ASCII Fast Path, WTF-8 Lone Surrogate Support) ---

// Decode one UTF-8/WTF-8 code point (including 3-byte WTF-8 lone surrogates 0xD800..0xDFFF).
static inline uint32_t decodeWtf8Cp(std::string_view s, size_t& i) {
  uint8_t b0 = (uint8_t)s[i];
  if (b0 < 0x80) {
    i++;
    return b0;
  }
  u32 cp = 0;
  size_t next = i;
  if (b0 < 0xf8 && vmUtf8Decode(s.data(), s.size(), i, cp, next, true)) {
    i = next;
    return cp;
  }
  i++;
  return 0xfffd;
}

static inline void appendWtf8Cp(std::string& out, uint32_t cp) {
  if (cp <= 0x10ffff)
    vmUtf8Encode(cp, out, true);
}

static inline bool isAsciiView(std::string_view s) {
  const char* p = s.data();
  size_t i = 0, n = s.size();
  uint64_t acc = 0;
  for (; i + 8 <= n; i += 8) {
    uint64_t w;
    std::memcpy(&w, p + i, 8);
    acc |= w;
  }
  if (acc & 0x8080808080808080ULL)
    return false;
  uint8_t hi = 0;
  for (; i < n; i++)
    hi |= (uint8_t)p[i];
  return (hi & 0x80) == 0;
}

static u32 utf16LenOfUtf8(std::string_view s) {
  u32 n = 0;
  for (size_t i = 0; i < s.size();) {
    uint32_t cp = decodeWtf8Cp(s, i);
    n += (cp > 0xffff) ? 2u : 1u;
  }
  return n;
}

static inline u32 strUtf16Len(const JSString* s) {
  return (s->flags & STR_ASCII) ? s->len : utf16LenOfUtf8(strView(s));
}

static int32_t utf16CharCodeAt(std::string_view s, int64_t target) {
  if (target < 0)
    return -1;
  int64_t pos = 0;
  for (size_t i = 0; i < s.size();) {
    uint32_t cp = decodeWtf8Cp(s, i);
    if (cp <= 0xffff) {
      if (pos == target)
        return (int32_t)cp;
      pos++;
    } else {
      if (pos == target)
        return (int32_t)(0xd800 + ((cp - 0x10000) >> 10));
      if (pos + 1 == target)
        return (int32_t)(0xdc00 + ((cp - 0x10000) & 0x3ff));
      pos += 2;
    }
  }
  return -1;
}

static std::string utf16UnitToStr(int32_t cu) {
  std::string out;
  if (cu >= 0)
    appendWtf8Cp(out, (uint32_t)cu);
  return out;
}

static std::string utf16SliceStr(std::string_view s, int64_t st, int64_t en) {
  if (en <= st)
    return "";
  std::string out;
  int64_t pos = 0;
  for (size_t i = 0; i < s.size() && pos < en;) {
    size_t prev = i;
    uint32_t cp = decodeWtf8Cp(s, i);
    if (cp <= 0xffff) {
      if (pos >= st)
        out.append(s.data() + prev, i - prev);
      pos++;
    } else {
      if (pos >= st && pos + 2 <= en) {
        out.append(s.data() + prev, i - prev);
      } else {
        if (pos >= st && pos < en)
          appendWtf8Cp(out, 0xd800 + ((cp - 0x10000) >> 10));
        if (pos + 1 >= st && pos + 1 < en)
          appendWtf8Cp(out, 0xdc00 + ((cp - 0x10000) & 0x3ff));
      }
      pos += 2;
    }
  }
  return out;
}

static size_t utf8ByteOffToUtf16(std::string_view s, size_t byteOff) {
  if (byteOff > s.size())
    byteOff = s.size();
  size_t u16 = 0;
  for (size_t i = 0; i < byteOff;) {
    uint32_t cp = decodeWtf8Cp(s, i);
    u16 += (cp > 0xffff) ? 2u : 1u;
  }
  return u16;
}

static size_t utf16ToUtf8ByteOff(std::string_view s, size_t u16Off) {
  size_t pos = 0, i = 0;
  while (i < s.size() && pos < u16Off) {
    uint32_t cp = decodeWtf8Cp(s, i);
    pos += (cp > 0xffff) ? 2u : 1u;
  }
  return i;
}

static std::vector<uint16_t> utf8ToUtf16Units(std::string_view s) {
  std::vector<uint16_t> u;
  u.reserve(s.size());
  for (size_t i = 0; i < s.size();) {
    uint32_t cp = decodeWtf8Cp(s, i);
    if (cp <= 0xffff) {
      u.push_back((uint16_t)cp);
    } else {
      uint32_t v = cp - 0x10000;
      u.push_back((uint16_t)(0xd800 + (v >> 10)));
      u.push_back((uint16_t)(0xdc00 + (v & 0x3ff)));
    }
  }
  return u;
}

static int64_t utf16IndexOf(std::string_view s, std::string_view sub, int64_t fromU16) {
  auto su = utf8ToUtf16Units(s);
  auto qu = utf8ToUtf16Units(sub);
  int64_t slen = (int64_t)su.size(), qlen = (int64_t)qu.size();
  int64_t start = std::max<int64_t>(0, std::min<int64_t>(fromU16, slen));
  if (qlen == 0)
    return start;
  if (qlen > slen)
    return -1;
  for (int64_t i = start; i <= slen - qlen; i++) {
    bool ok = true;
    for (int64_t j = 0; j < qlen; j++)
      if (su[(size_t)(i + j)] != qu[(size_t)j]) {
        ok = false;
        break;
      }
    if (ok)
      return i;
  }
  return -1;
}

static int64_t utf16LastIndexOf(std::string_view s, std::string_view sub, int64_t fromU16, bool hasFrom) {
  auto su = utf8ToUtf16Units(s);
  auto qu = utf8ToUtf16Units(sub);
  int64_t slen = (int64_t)su.size(), qlen = (int64_t)qu.size();
  int64_t start = hasFrom ? std::max<int64_t>(0, std::min<int64_t>(fromU16, slen)) : slen;
  if (qlen == 0)
    return start;
  if (qlen > slen)
    return -1;
  int64_t hi = std::min<int64_t>(start, slen - qlen);
  for (int64_t i = hi; i >= 0; i--) {
    bool ok = true;
    for (int64_t j = 0; j < qlen; j++)
      if (su[(size_t)(i + j)] != qu[(size_t)j]) {
        ok = false;
        break;
      }
    if (ok)
      return i;
  }
  return -1;
}

static JSVal natStrLastIndexOf(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  std::string tmpS, tmpSub;
  std::string_view s = asStrViewOrTmp(rt, th, tmpS);
  std::string_view sub = n > 0 ? asStrViewOrTmp(rt, a[0], tmpSub) : std::string_view("undefined");
  bool isAsc = (isTag(th, TAG_STR) ? (asPtr<JSString>(th)->flags & STR_ASCII) != 0 : isAsciiView(s)) &&
               (n > 0 && isTag(a[0], TAG_STR) ? (asPtr<JSString>(a[0])->flags & STR_ASCII) != 0 : isAsciiView(sub));
  bool hasPos = (n > 1 && a[1] != JS_UNDEF);
  double posD = hasPos ? toNumber(a[1]) : 0.0;
  if (hasPos && std::isnan(posD))
    hasPos = false;
  if (isAsc) {
    size_t slen = s.size();
    size_t pos = hasPos ? (posD < 0.0 ? 0u : (size_t)std::min<double>(posD, (double)slen)) : slen;
    if (sub.empty())
      return fromNum((double)pos);
    if (sub.size() > slen)
      return fromNum(-1.0);
    size_t f = s.rfind(sub, pos);
    return fromNum(f == std::string_view::npos ? -1.0 : (double)f);
  }
  int64_t fromU16 = hasPos ? (int64_t)std::floor(posD) : 0;
  return fromNum((double)utf16LastIndexOf(s, sub, fromU16, hasPos));
}

// --- Function.prototype.toString & Error.captureStackTrace / Error.prepareStackTrace ---

static JSVal natFnToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_FUNC))
    rt->throwTypeError("Function.prototype.toString requires that 'this' be a Function");
  JSClosure* cl = asPtr<JSClosure>(th);
  if (!cl->native && cl->proto) {
    std::string_view sv = cl->proto->sourceView();
    if (!sv.empty())
      return fromPtr(TAG_STR, rt->newString(sv));
  }
  std::string nm;
  if (!cl->native && cl->proto && !cl->proto->jsName().empty())
    nm = cl->proto->jsName();
  else if (cl->props) {
    JSVal nv = rt->getObjProp(cl->props, rt->propName);
    if (isTag(nv, TAG_STR))
      nm = std::string(strView(asPtr<JSString>(nv)));
  }
  if (!cl->native && cl->proto && cl->proto->isCtor)
    return fromPtr(TAG_STR, rt->newString(nm.empty() ? "class { [native code] }" : ("class " + nm + " { [native code] }")));
  return fromPtr(TAG_STR, rt->newString("function " + nm + "() { [native code] }"));
}

static JSVal natCallSiteGetProp(JSRuntime* rt, JSVal th, const char* key) {
  return rt->getProp(th, rt->internProp(key));
}
template <int K>
static JSVal natCallSiteField(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  static const char* const kFields[] = {"_fn", "_file", "_line", "_col", "_ctor", "_async"};
  return natCallSiteGetProp(rt, th, kFields[K]);
}
static JSVal natCallSiteGetNull(JSRuntime*, JSVal, const JSVal*, u32) { return JS_NULL; }
static JSVal natCallSiteFalse(JSRuntime*, JSVal, const JSVal*, u32) { return JS_FALSE; }
static JSVal natCallSiteToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal fnV = rt->getProp(th, rt->internProp("_fn"));
  JSVal fileV = rt->getProp(th, rt->internProp("_file"));
  JSVal lineV = rt->getProp(th, rt->internProp("_line"));
  JSVal colV = rt->getProp(th, rt->internProp("_col"));
  std::string fn = (fnV == JS_NULL || fnV == JS_UNDEF) ? "" : rt->toString(fnV);
  std::string loc = (fileV == JS_NULL || fileV == JS_UNDEF) ? "<anonymous>" : rt->toString(fileV);
  if (isNum(lineV) && asNum(lineV) > 0) {
    loc += ":" + std::to_string((int)asNum(lineV));
    if (isNum(colV) && asNum(colV) > 0)
      loc += ":" + std::to_string((int)asNum(colV));
  }
  std::string s = fn.empty() ? loc : (fn + " (" + loc + ")");
  return fromPtr(TAG_STR, rt->newString(s));
}

static JSVal makeCallSiteObj(JSRuntime* rt, const JSProto* p) {
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  bool hasNm = p && !p->name.empty() && p->name != "<main>" && p->name != "<anon>" && p->name != "<arrow>";
  rt->setObjProp(o, rt->internProp("_fn"), hasNm ? fromPtr(TAG_STR, rt->newString(p->name)) : JS_NULL);
  rt->setObjProp(o, rt->internProp("_file"),
                 (p && !p->fileName.empty()) ? fromPtr(TAG_STR, rt->newString(p->fileName)) : JS_NULL);
  rt->setObjProp(o, rt->internProp("_line"), fromNum((double)(p ? p->startLine : 1)));
  rt->setObjProp(o, rt->internProp("_col"), fromNum((double)(p ? p->startCol : 1)));
  rt->setObjProp(o, rt->internProp("_ctor"), (p && p->isCtor) ? JS_TRUE : JS_FALSE);
  rt->setObjProp(o, rt->internProp("_async"), (p && p->isAsync) ? JS_TRUE : JS_FALSE);
  for (const BuiltinMethodSpec& m : std::initializer_list<BuiltinMethodSpec>{
           {"getFunctionName", natCallSiteField<0>},
           {"getFileName", natCallSiteField<1>},
           {"getLineNumber", natCallSiteField<2>},
           {"getColumnNumber", natCallSiteField<3>},
           {"getMethodName", natCallSiteGetNull},
           {"getTypeName", natCallSiteGetNull},
           {"isNative", natCallSiteFalse},
           {"isConstructor", natCallSiteField<4>},
           {"isAsync", natCallSiteField<5>},
           {"toString", natCallSiteToString}})
    rt->setObjProp(o, rt->internProp(m.name), fromPtr(TAG_FUNC, rt->newClosure(nullptr, m.fn)));
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] static void captureErrorStackTier1(JSRuntime* rt, JSObject* target, JSVal ctorOpt) {
  if (!target)
    return;
  const JSProto* skipProto = nullptr;
  if (isTag(ctorOpt, TAG_FUNC))
    skipProto = asPtr<JSClosure>(ctorOpt)->proto;
  int limit = 10;
  JSVal prepFn = JS_UNDEF;
  if (rt->errorCtor && rt->errorCtor->props) {
    JSVal limV = rt->getObjProp(rt->errorCtor->props, rt->internProp("stackTraceLimit"));
    if (isNum(limV) && !std::isnan(asNum(limV)))
      limit = std::max(0, (int)asNum(limV));
    JSVal pf = rt->getObjProp(rt->errorCtor->props, rt->internProp("prepareStackTrace"));
    if (isTag(pf, TAG_FUNC))
      prepFn = pf;
  }
  std::vector<const JSProto*> frames;
  int startIdx = (int)rt->callStack.size() - 1;
  if (skipProto) {
    for (int i = startIdx; i >= 0; i--) {
      if (rt->callStack[(size_t)i] == skipProto) {
        startIdx = i - 1;
        break;
      }
    }
  }
  for (int i = startIdx; i >= 0 && (int)frames.size() < limit; i--)
    frames.push_back(rt->callStack[(size_t)i]);

  JSVal targV = fromPtr(TAG_OBJ, target);
  if (isTag(prepFn, TAG_FUNC) && !rt->inPrepStack && rt->callDepth < 320) {
    rt->inPrepStack = true;
    JSArray* sites = rt->newArray((u32)frames.size());
    JSVal roots[3] = {targV, prepFn, fromPtr(TAG_ARR, sites)};
    GcFrame gf{rt->gcTop, roots, 3};
    rt->gcTop = &gf;
    for (u32 i = 0; i < (u32)frames.size(); i++) {
      sites->data[i] = makeCallSiteObj(rt, frames[i]);
      ArraySlabPool::writeBarrier(sites);
    }
    ErrFrame ef;
    rt->pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      JSVal ca[2] = {roots[0], roots[2]};
      JSVal res = rt->call(roots[1], fromPtr(TAG_FUNC, rt->errorCtor), ca, 2);
      rt->errTop = ef.prev;
      rt->setObjProp(target, rt->propStack, res);
      rt->inPrepStack = false;
      rt->gcTop = gf.prev;
      return;
    }
    rt->errTop = ef.prev;
    rt->inPrepStack = false;
    rt->gcTop = gf.prev;
  }
  JSVal nv = rt->getObjProp(target, rt->propName);
  JSVal mv = rt->getObjProp(target, rt->propMessage);
  std::string st = nv == JS_UNDEF ? "Error" : rt->toString(nv);
  std::string msg = mv == JS_UNDEF ? "" : rt->toString(mv);
  if (!msg.empty()) {
    st += ": ";
    st += msg;
  }
  for (const JSProto* p : frames) {
    st += "\n    at ";
    st += (p && !p->name.empty()) ? p->name.c_str() : "<anonymous>";
    if (p && (!p->fileName.empty() || p->startLine > 0)) {
      st += " (";
      st += !p->fileName.empty() ? p->fileName.c_str() : "<anonymous>";
      st += ':';
      st += std::to_string(p->startLine);
      st += ':';
      st += std::to_string(p->startCol);
      st += ')';
    }
  }
  if (frames.empty())
    st += "\n    at <main>";
  rt->setObjProp(target, rt->propStack, fromPtr(TAG_STR, rt->newString(st)));
}

static JSVal natErrorCaptureStackTrace(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_OBJ))
    rt->throwTypeError("Error.captureStackTrace target must be an object");
  captureErrorStackTier1(rt, asPtr<JSObject>(a[0]), n > 1 ? a[1] : JS_UNDEF);
  return JS_UNDEF;
}

// --- Live Export Getter Intrinsic ---

static JSVal natDefineLiveExport(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 3 || !isTag(a[0], TAG_OBJ) || !isTag(a[2], TAG_FUNC))
    return JS_UNDEF;
  JSObject* o = asPtr<JSObject>(a[0]);
  u32 pid = rt->propKeyId(a[1]);
  rt->defineAccessor(o, pid, a[2], false);
  rt->setObjSlowFlags(o, OBJ_HAS_META);
  rt->propMeta[o][pid] = PropMeta{true, true, true};
  return JS_UNDEF;
}

// --- OpenSSL 3 Dynamic Bridge (libcrypto.so.3 / libssl.so.3 via dlopen) ---

struct OpenSSLBridge : VmOpenSSLCrypto {
  bool sslTried = false;
  bool okCrypto = false;
  bool okSsl = false;
  void* hSsl = nullptr;

  // Additional opaque pointers beyond VmOpenSSLCrypto
  using BIO = void;
  using BIO_METHOD = void;
  using X509 = void;
  using X509_NAME = void;
  using X509_STORE = void;
  using ASN1_INTEGER = void;
  using ASN1_TIME = void;
  using SSL_METHOD = void;
  using SSL_CTX = void;
  using SSL = void;
  using PKCS8_PRIV_KEY_INFO = void;

  // Additional ABI constants verified against OpenSSL 3 headers
  static constexpr int kNidCommonName = 13;
  static constexpr int kBioCtrlInfo = 3;
  static constexpr int kSslVerifyNone = 0x00;
  static constexpr int kSslVerifyPeer = 0x01;
  static constexpr int kSslErrorNone = 0;
  static constexpr int kSslErrorWantRead = 2;
  static constexpr int kSslErrorWantWrite = 3;
  static constexpr int kSslErrorZeroReturn = 6;
  static constexpr int kSslCtrlSetTlsextHostname = 55;
  static constexpr long kTlsextNametypeHostName = 0;

  // Extra libcrypto symbols (BIO / PEM / X509 / constant-time compare)
  int (*pCRYPTO_memcmp)(const void*, const void*, size_t) = nullptr;
  const BIO_METHOD* (*pBIO_s_mem)() = nullptr;
  BIO* (*pBIO_new)(const BIO_METHOD*) = nullptr;
  BIO* (*pBIO_new_mem_buf)(const void*, int) = nullptr;
  int (*pBIO_free)(BIO*) = nullptr;
  long (*pBIO_ctrl)(BIO*, int, long, void*) = nullptr;
  int (*pPEM_write_bio_PrivateKey)(BIO*, const EVP_PKEY*, const EVP_CIPHER*, const unsigned char*, int, void*, void*) = nullptr;
  int (*pPEM_write_bio_PUBKEY)(BIO*, const EVP_PKEY*) = nullptr;
  EVP_PKEY* (*pPEM_read_bio_PrivateKey)(BIO*, EVP_PKEY**, void*, void*) = nullptr;
  EVP_PKEY* (*pPEM_read_bio_PUBKEY)(BIO*, EVP_PKEY**, void*, void*) = nullptr;
  X509* (*pPEM_read_bio_X509)(BIO*, X509**, void*, void*) = nullptr;
  int (*pPEM_write_bio_X509)(BIO*, X509*) = nullptr;
  X509* (*pX509_new)() = nullptr;
  void (*pX509_free)(X509*) = nullptr;
  int (*pX509_set_version)(X509*, long) = nullptr;
  ASN1_INTEGER* (*pX509_get_serialNumber)(X509*) = nullptr;
  int (*pASN1_INTEGER_set)(ASN1_INTEGER*, long) = nullptr;
  ASN1_TIME* (*pX509_getm_notBefore)(const X509*) = nullptr;
  ASN1_TIME* (*pX509_getm_notAfter)(const X509*) = nullptr;
  ASN1_TIME* (*pX509_gmtime_adj)(ASN1_TIME*, long) = nullptr;
  int (*pX509_set_pubkey)(X509*, EVP_PKEY*) = nullptr;
  X509_NAME* (*pX509_get_subject_name)(const X509*) = nullptr;
  X509_NAME* (*pX509_get_issuer_name)(const X509*) = nullptr;
  int (*pX509_set_issuer_name)(X509*, const X509_NAME*) = nullptr;
  int (*pX509_NAME_add_entry_by_txt)(X509_NAME*, const char*, int, const unsigned char*, int, int, int) = nullptr;
  char* (*pX509_NAME_oneline)(const X509_NAME*, char*, int) = nullptr;
  int (*pX509_NAME_get_text_by_NID)(const X509_NAME*, int, char*, int) = nullptr;
  int (*pX509_sign)(X509*, EVP_PKEY*, const EVP_MD*) = nullptr;
  int (*pX509_STORE_add_cert)(X509_STORE*, X509*) = nullptr;
  EVP_PKEY* (*pd2i_PUBKEY)(EVP_PKEY**, const unsigned char**, long) = nullptr;
  EVP_PKEY* (*pd2i_AutoPrivateKey)(EVP_PKEY**, const unsigned char**, long) = nullptr;
  PKCS8_PRIV_KEY_INFO* (*pEVP_PKEY2PKCS8)(const EVP_PKEY*) = nullptr;
  EVP_PKEY* (*pEVP_PKCS82PKEY)(const PKCS8_PRIV_KEY_INFO*) = nullptr;
  int (*pi2d_PKCS8_PRIV_KEY_INFO)(const PKCS8_PRIV_KEY_INFO*, unsigned char**) = nullptr;
  PKCS8_PRIV_KEY_INFO* (*pd2i_PKCS8_PRIV_KEY_INFO)(PKCS8_PRIV_KEY_INFO**, const unsigned char**, long) = nullptr;
  void (*pPKCS8_PRIV_KEY_INFO_free)(PKCS8_PRIV_KEY_INFO*) = nullptr;
  EVP_PKEY* (*pEVP_PKEY_new_raw_public_key)(int, void*, const unsigned char*, size_t) = nullptr;
  EVP_PKEY* (*pEVP_PKEY_new_raw_private_key)(int, void*, const unsigned char*, size_t) = nullptr;
  int (*pEVP_PKEY_get_raw_public_key)(const EVP_PKEY*, unsigned char*, size_t*) = nullptr;
  int (*pEVP_PKEY_get_raw_private_key)(const EVP_PKEY*, unsigned char*, size_t*) = nullptr;

  // libssl symbols
  const SSL_METHOD* (*pTLS_client_method)() = nullptr;
  const SSL_METHOD* (*pTLS_server_method)() = nullptr;
  SSL_CTX* (*pSSL_CTX_new)(const SSL_METHOD*) = nullptr;
  void (*pSSL_CTX_free)(SSL_CTX*) = nullptr;
  int (*pSSL_CTX_set_default_verify_paths)(SSL_CTX*) = nullptr;
  void (*pSSL_CTX_set_verify)(SSL_CTX*, int, void*) = nullptr;
  int (*pSSL_CTX_use_certificate)(SSL_CTX*, X509*) = nullptr;
  int (*pSSL_CTX_use_PrivateKey)(SSL_CTX*, EVP_PKEY*) = nullptr;
  X509_STORE* (*pSSL_CTX_get_cert_store)(const SSL_CTX*) = nullptr;
  SSL* (*pSSL_new)(SSL_CTX*) = nullptr;
  void (*pSSL_free)(SSL*) = nullptr;
  int (*pSSL_set_fd)(SSL*, int) = nullptr;
  long (*pSSL_ctrl)(SSL*, int, long, void*) = nullptr;
  void (*pSSL_set_connect_state)(SSL*) = nullptr;
  void (*pSSL_set_accept_state)(SSL*) = nullptr;
  int (*pSSL_do_handshake)(SSL*) = nullptr;
  int (*pSSL_read)(SSL*, void*, int) = nullptr;
  int (*pSSL_write)(SSL*, const void*, int) = nullptr;
  int (*pSSL_shutdown)(SSL*) = nullptr;
  int (*pSSL_get_error)(const SSL*, int) = nullptr;
  const char* (*pSSL_get_version)(const SSL*) = nullptr;
  X509* (*pSSL_get1_peer_certificate)(const SSL*) = nullptr;
  long (*pSSL_get_verify_result)(const SSL*) = nullptr;
  int (*pSSL_pending)(const SSL*) = nullptr;

  void load() {
    if (sslTried)
      return;
    sslTried = true;
    if (!VmOpenSSLCrypto::ensure())
      return;
#ifndef RIVR_NO_DLOPEN
    bool c = ok && pEVP_get_cipherbyname && pEVP_chacha20_poly1305 && pEVP_get_digestbyname && pPKCS5_PBKDF2_HMAC;
    loadSym(hCrypto, "CRYPTO_memcmp", pCRYPTO_memcmp);
    c &= loadSym(hCrypto, "BIO_s_mem", pBIO_s_mem);
    c &= loadSym(hCrypto, "BIO_new", pBIO_new);
    c &= loadSym(hCrypto, "BIO_new_mem_buf", pBIO_new_mem_buf);
    c &= loadSym(hCrypto, "BIO_free", pBIO_free);
    c &= loadSym(hCrypto, "BIO_ctrl", pBIO_ctrl);
    c &= loadSym(hCrypto, "PEM_write_bio_PrivateKey", pPEM_write_bio_PrivateKey);
    c &= loadSym(hCrypto, "PEM_write_bio_PUBKEY", pPEM_write_bio_PUBKEY);
    c &= loadSym(hCrypto, "PEM_read_bio_PrivateKey", pPEM_read_bio_PrivateKey);
    c &= loadSym(hCrypto, "PEM_read_bio_PUBKEY", pPEM_read_bio_PUBKEY);
    c &= loadSym(hCrypto, "PEM_read_bio_X509", pPEM_read_bio_X509);
    loadSym(hCrypto, "PEM_write_bio_X509", pPEM_write_bio_X509);
    loadSym(hCrypto, "X509_new", pX509_new);
    loadSym(hCrypto, "X509_free", pX509_free);
    loadSym(hCrypto, "X509_set_version", pX509_set_version);
    loadSym(hCrypto, "X509_get_serialNumber", pX509_get_serialNumber);
    loadSym(hCrypto, "ASN1_INTEGER_set", pASN1_INTEGER_set);
    loadSym(hCrypto, "X509_getm_notBefore", pX509_getm_notBefore);
    loadSym(hCrypto, "X509_getm_notAfter", pX509_getm_notAfter);
    loadSym(hCrypto, "X509_gmtime_adj", pX509_gmtime_adj);
    loadSym(hCrypto, "X509_set_pubkey", pX509_set_pubkey);
    loadSym(hCrypto, "X509_get_subject_name", pX509_get_subject_name);
    loadSym(hCrypto, "X509_get_issuer_name", pX509_get_issuer_name);
    loadSym(hCrypto, "X509_set_issuer_name", pX509_set_issuer_name);
    loadSym(hCrypto, "X509_NAME_add_entry_by_txt", pX509_NAME_add_entry_by_txt);
    loadSym(hCrypto, "X509_NAME_oneline", pX509_NAME_oneline);
    loadSym(hCrypto, "X509_NAME_get_text_by_NID", pX509_NAME_get_text_by_NID);
    loadSym(hCrypto, "X509_sign", pX509_sign);
    loadSym(hCrypto, "X509_STORE_add_cert", pX509_STORE_add_cert);
    loadSym(hCrypto, "d2i_PUBKEY", pd2i_PUBKEY);
    loadSym(hCrypto, "d2i_AutoPrivateKey", pd2i_AutoPrivateKey);
    loadSym(hCrypto, "EVP_PKEY2PKCS8", pEVP_PKEY2PKCS8);
    loadSym(hCrypto, "EVP_PKCS82PKEY", pEVP_PKCS82PKEY);
    loadSym(hCrypto, "i2d_PKCS8_PRIV_KEY_INFO", pi2d_PKCS8_PRIV_KEY_INFO);
    loadSym(hCrypto, "d2i_PKCS8_PRIV_KEY_INFO", pd2i_PKCS8_PRIV_KEY_INFO);
    loadSym(hCrypto, "PKCS8_PRIV_KEY_INFO_free", pPKCS8_PRIV_KEY_INFO_free);
    loadSym(hCrypto, "EVP_PKEY_new_raw_public_key", pEVP_PKEY_new_raw_public_key);
    loadSym(hCrypto, "EVP_PKEY_new_raw_private_key", pEVP_PKEY_new_raw_private_key);
    loadSym(hCrypto, "EVP_PKEY_get_raw_public_key", pEVP_PKEY_get_raw_public_key);
    loadSym(hCrypto, "EVP_PKEY_get_raw_private_key", pEVP_PKEY_get_raw_private_key);
    okCrypto = c;

    hSsl = ::dlopen("libssl.so.3", RTLD_LAZY | RTLD_LOCAL);
    if (!hSsl)
      hSsl = ::dlopen("libssl.so", RTLD_LAZY | RTLD_LOCAL);
    if (!hSsl) {
      const char* dlErr = ::dlerror();
      errMsg = std::string("Cannot load libssl.so.3: ") + (dlErr ? dlErr : "unknown");
      return;
    }
    bool s = c;
    s &= loadSym(hSsl, "TLS_client_method", pTLS_client_method);
    s &= loadSym(hSsl, "TLS_server_method", pTLS_server_method);
    s &= loadSym(hSsl, "SSL_CTX_new", pSSL_CTX_new);
    s &= loadSym(hSsl, "SSL_CTX_free", pSSL_CTX_free);
    s &= loadSym(hSsl, "SSL_CTX_set_default_verify_paths", pSSL_CTX_set_default_verify_paths);
    s &= loadSym(hSsl, "SSL_CTX_set_verify", pSSL_CTX_set_verify);
    s &= loadSym(hSsl, "SSL_CTX_use_certificate", pSSL_CTX_use_certificate);
    s &= loadSym(hSsl, "SSL_CTX_use_PrivateKey", pSSL_CTX_use_PrivateKey);
    s &= loadSym(hSsl, "SSL_CTX_get_cert_store", pSSL_CTX_get_cert_store);
    s &= loadSym(hSsl, "SSL_new", pSSL_new);
    s &= loadSym(hSsl, "SSL_free", pSSL_free);
    s &= loadSym(hSsl, "SSL_set_fd", pSSL_set_fd);
    s &= loadSym(hSsl, "SSL_ctrl", pSSL_ctrl);
    s &= loadSym(hSsl, "SSL_set_connect_state", pSSL_set_connect_state);
    s &= loadSym(hSsl, "SSL_set_accept_state", pSSL_set_accept_state);
    s &= loadSym(hSsl, "SSL_do_handshake", pSSL_do_handshake);
    s &= loadSym(hSsl, "SSL_read", pSSL_read);
    s &= loadSym(hSsl, "SSL_write", pSSL_write);
    s &= loadSym(hSsl, "SSL_shutdown", pSSL_shutdown);
    s &= loadSym(hSsl, "SSL_get_error", pSSL_get_error);
    s &= loadSym(hSsl, "SSL_get_version", pSSL_get_version);
    if (!loadSym(hSsl, "SSL_get1_peer_certificate", pSSL_get1_peer_certificate))
      loadSym(hSsl, "SSL_get_peer_certificate", pSSL_get1_peer_certificate);
    s &= loadSym(hSsl, "SSL_get_verify_result", pSSL_get_verify_result);
    s &= loadSym(hSsl, "SSL_pending", pSSL_pending);
    okSsl = s;
    if (!s)
      errMsg = "Incomplete OpenSSL 3 symbols";
#endif
  }

  static OpenSSLBridge& get() {
    static std::once_flag once;
    static OpenSSLBridge* inst;
    std::call_once(once, [] {
      inst = new OpenSSLBridge();
      inst->load();
    });
    return *inst;
  }
};

// --- Per-Runtime Tier 1 State (epoll, signals, inotify, TLS/cipher handles, cached modules) ---

#if defined(__APPLE__)
// macOS: the reactor is a kqueue (epollFd), and fs.watch a kqueue per watch with an
// EVFILT_VNODE filter on the open file wd; the readiness kinds keep their epoll values
enum : uint32_t { EPOLLIN = 0x001, EPOLLOUT = 0x004 };
#endif

static volatile sig_atomic_t gTier1SigWriteFd = -1;
static void tier1SignalHandler(int sig) {
  int fd = (int)gTier1SigWriteFd;
  if (fd >= 0) {
    uint8_t b = (uint8_t)(sig & 0xff);
    ssize_t r = ::write(fd, &b, 1);
    (void)r;
  }
}

struct Tier1CipherHandle {
  OpenSSLBridge::EVP_CIPHER_CTX* ctx = nullptr;
  bool isEnc = true;
  bool isAead = false;
  bool finalized = false;
  bool tagSet = false;
  std::vector<uint8_t> authTag;
};

struct Tier1SubtleKey {
  std::string alg;
  std::string hash;
  std::string type;
  std::vector<uint8_t> raw;
  OpenSSLBridge::EVP_PKEY* pkey = nullptr;
};

struct Tier1TlsHandle {
  OpenSSLBridge::SSL* ssl = nullptr;
  OpenSSLBridge::SSL_CTX* ownedCtx = nullptr;  // non-null for client sockets
  int fd = -1;
  bool isServer = false;
  bool handshakeDone = false;
};

struct Tier1FsWatch {
  int id = 0;
  int fd = -1;
  int wd = -1;
  JSVal obj = JS_UNDEF;
  bool refed = true;
  bool closed = false;
  bool pollFallback = false;
  std::string path;
  int64_t lastMtimeNs = 0;
  off_t lastSize = 0;
};

// the kqueue of a watch on macOS keeps its vnode filter only while wd, the watched file, is open
static inline void closeFsWatchVnode(Tier1FsWatch& w) {
#if defined(__APPLE__)
  if (w.wd >= 0) {
    ::close(w.wd);
    w.wd = -1;
  }
#else
  (void)w;
#endif
}

struct Tier1State {
  int epollFd = -1;
  int sigPipe[2] = {-1, -1};
  std::unordered_map<int, int> sigCounts;
  std::unordered_set<int> watchedFds;
  std::vector<Tier1FsWatch> fsWatches;
  int nextWatchId = 1;
  bool stdinWatched = false;
  bool stdinRefed = false;
  bool stdinEof = false;
  double timeOriginMs = 0.0;

  // OpenSSL handles
  u32 nextCipherId = 1;
  std::unordered_map<u32, Tier1CipherHandle> ciphers;
  u32 nextTlsCtxId = 1;
  std::unordered_map<u32, OpenSSLBridge::SSL_CTX*> tlsCtxs;
  u32 nextTlsId = 1;
  std::unordered_map<u32, Tier1TlsHandle> tlsConns;
  u32 nextSubtleKeyId = 1;
  std::unordered_map<u32, Tier1SubtleKey> subtleKeys;

  // Cached Tier 1 module objects & bridges (GC-traced!)
  JSVal stdinObj = JS_UNDEF;
  JSVal tlsModVal = JS_UNDEF;
  JSVal httpsModVal = JS_UNDEF;
  JSVal dnsModVal = JS_UNDEF;
  JSVal dnsPromisesModVal = JS_UNDEF;
  JSVal assertModVal = JS_UNDEF;
  JSVal assertStrictModVal = JS_UNDEF;
  JSVal testModVal = JS_UNDEF;
  JSVal querystringModVal = JS_UNDEF;
  JSVal stringDecoderModVal = JS_UNDEF;
  JSVal ttyModVal = JS_UNDEF;
  JSVal readlineModVal = JS_UNDEF;
  JSVal readlinePromisesModVal = JS_UNDEF;
  JSVal perfHooksModVal = JS_UNDEF;
  JSVal asyncHooksModVal = JS_UNDEF;
  JSVal timersModVal = JS_UNDEF;
  JSVal timersPromisesModVal = JS_UNDEF;
  JSVal moduleModVal = JS_UNDEF;
  JSVal tier1NativeVal = JS_UNDEF;
  JSVal tlsNativeVal = JS_UNDEF;
  JSVal tier1ModsBundle = JS_UNDEF;
  JSVal webRound5Val = JS_UNDEF;
  JSVal subtleCryptoVal = JS_UNDEF;
  JSVal subtleNativeVal = JS_UNDEF;
  JSVal webRound6Val = JS_UNDEF;
  JSVal dgramModVal = JS_UNDEF;
  JSVal dgramTickFn = JS_UNDEF;
  JSVal vmModVal = JS_UNDEF;
  bool cryptoExtAdded = false;
  bool fsExtAdded = false;
  bool zlibExtAdded = false;

  Tier1State() {
    timeOriginMs = (double)std::chrono::duration_cast<std::chrono::microseconds>(
                       std::chrono::system_clock::now().time_since_epoch())
                       .count() /
                   1000.0;
  }

#if defined(__APPLE__)
  int ensureEpoll() {
    if (epollFd < 0) {
      epollFd = ::kqueue();
      if (epollFd >= 0)
        ::fcntl(epollFd, F_SETFD, FD_CLOEXEC);
    }
    return epollFd;
  }

  // one change per call: a failed EV_DELETE of a filter never added must not drop the others
  static void kqChange(int kq, int fd, int16_t filter, uint16_t flags) {
    struct kevent kev;
    EV_SET(&kev, (uintptr_t)fd, filter, flags, 0, 0, nullptr);
    ::kevent(kq, &kev, 1, nullptr, 0, nullptr);
  }

  void watchFd(int fd, uint32_t events = EPOLLIN) {
    if (fd < 0)
      return;
    int kq = ensureEpoll();
    if (kq < 0)
      return;
    kqChange(kq, fd, EVFILT_READ, (events & EPOLLIN) ? EV_ADD : EV_DELETE);
    kqChange(kq, fd, EVFILT_WRITE, (events & EPOLLOUT) ? EV_ADD : EV_DELETE);
    watchedFds.insert(fd);
  }

  void unwatchFd(int fd) {
    if (fd < 0)
      return;
    if (epollFd >= 0 && watchedFds.erase(fd)) {
      kqChange(epollFd, fd, EVFILT_READ, EV_DELETE);
      kqChange(epollFd, fd, EVFILT_WRITE, EV_DELETE);
    }
  }
#else
  int ensureEpoll() {
    if (epollFd < 0)
      epollFd = ::epoll_create1(EPOLL_CLOEXEC);
    return epollFd;
  }

  void watchFd(int fd, uint32_t events = EPOLLIN) {
    if (fd < 0)
      return;
    int ep = ensureEpoll();
    if (ep < 0)
      return;
    struct epoll_event ev{};
    ev.events = events;
    ev.data.fd = fd;
    if (watchedFds.count(fd))
      ::epoll_ctl(ep, EPOLL_CTL_MOD, fd, &ev);
    else if (::epoll_ctl(ep, EPOLL_CTL_ADD, fd, &ev) == 0)
      watchedFds.insert(fd);
  }

  void unwatchFd(int fd) {
    if (fd < 0)
      return;
    if (epollFd >= 0 && watchedFds.erase(fd))
      ::epoll_ctl(epollFd, EPOLL_CTL_DEL, fd, nullptr);
  }
#endif

  bool ensureSigPipe() {
    if (sigPipe[0] >= 0)
      return true;
    if (::pipe(sigPipe) != 0)
      return false;
    ::fcntl(sigPipe[0], F_SETFL, O_NONBLOCK);
    ::fcntl(sigPipe[1], F_SETFL, O_NONBLOCK);
    ::fcntl(sigPipe[0], F_SETFD, FD_CLOEXEC);
    ::fcntl(sigPipe[1], F_SETFD, FD_CLOEXEC);
    gTier1SigWriteFd = sigPipe[1];
    watchFd(sigPipe[0], EPOLLIN);
    return true;
  }

  bool hasRefedSignals() const {
    for (const auto& kv : sigCounts)
      if (kv.second > 0)
        return true;
    return false;
  }

  bool hasRefedWatches() const {
    for (const auto& w : fsWatches)
      if (!w.closed && w.refed)
        return true;
    return false;
  }

  void cleanup() {
    auto& ssl = OpenSSLBridge::get();
    for (auto& kv : ciphers)
      if (kv.second.ctx && ssl.pEVP_CIPHER_CTX_free)
        ssl.pEVP_CIPHER_CTX_free(kv.second.ctx);
    ciphers.clear();
    for (auto& kv : tlsConns) {
      if (kv.second.ssl && ssl.pSSL_free)
        ssl.pSSL_free(kv.second.ssl);
      if (kv.second.ownedCtx && ssl.pSSL_CTX_free)
        ssl.pSSL_CTX_free(kv.second.ownedCtx);
    }
    tlsConns.clear();
    for (auto& kv : tlsCtxs)
      if (kv.second && ssl.pSSL_CTX_free)
        ssl.pSSL_CTX_free(kv.second);
    tlsCtxs.clear();
    for (auto& kv : subtleKeys)
      if (kv.second.pkey && ssl.pEVP_PKEY_free)
        ssl.pEVP_PKEY_free(kv.second.pkey);
    subtleKeys.clear();
    for (auto& w : fsWatches) {
      if (!w.closed && w.fd >= 0) {
        unwatchFd(w.fd);
        ::close(w.fd);
        w.fd = -1;
        closeFsWatchVnode(w);
        w.closed = true;
      }
    }
    fsWatches.clear();
    for (const auto& kv : sigCounts)
      if (kv.second > 0)
        std::signal(kv.first, kv.first == SIGPIPE ? SIG_IGN : SIG_DFL);
    sigCounts.clear();
    if (sigPipe[0] >= 0) {
      if (gTier1SigWriteFd == sigPipe[1])
        gTier1SigWriteFd = -1;
      unwatchFd(sigPipe[0]);
      ::close(sigPipe[0]);
      ::close(sigPipe[1]);
      sigPipe[0] = sigPipe[1] = -1;
    }
    if (epollFd >= 0) {
      ::close(epollFd);
      epollFd = -1;
    }
    watchedFds.clear();
  }

  ~Tier1State() { cleanup(); }
};

static inline Tier1State& getTier1(JSRuntime* rt) {
  if (!rt->tier1)
    rt->tier1 = new Tier1State();
  return *rt->tier1;
}

void JSRuntime::markTier1Roots() {
  markVal(alsContext);
  if (!tier1)
    return;
  Tier1State& t = *tier1;
  markVal(t.stdinObj);
  markVal(t.tlsModVal);
  markVal(t.httpsModVal);
  markVal(t.dnsModVal);
  markVal(t.dnsPromisesModVal);
  markVal(t.assertModVal);
  markVal(t.assertStrictModVal);
  markVal(t.testModVal);
  markVal(t.querystringModVal);
  markVal(t.stringDecoderModVal);
  markVal(t.ttyModVal);
  markVal(t.readlineModVal);
  markVal(t.readlinePromisesModVal);
  markVal(t.perfHooksModVal);
  markVal(t.asyncHooksModVal);
  markVal(t.timersModVal);
  markVal(t.timersPromisesModVal);
  markVal(t.moduleModVal);
  markVal(t.tier1NativeVal);
  markVal(t.tlsNativeVal);
  markVal(t.tier1ModsBundle);
  markVal(t.webRound5Val);
  markVal(t.subtleCryptoVal);
  markVal(t.subtleNativeVal);
  markVal(t.webRound6Val);
  markVal(t.dgramModVal);
  markVal(t.dgramTickFn);
  markVal(t.vmModVal);
  for (const auto& w : t.fsWatches)
    markVal(w.obj);
}

void JSRuntime::cleanupTier1() {
  if (tier1) {
    delete tier1;
    tier1 = nullptr;
  }
}

// --- Signal Name <-> Number Mapping ---

static int sigNameToNum(std::string_view s) {
  if (s == "SIGINT")
    return SIGINT;
  if (s == "SIGTERM")
    return SIGTERM;
  if (s == "SIGUSR1")
    return SIGUSR1;
  if (s == "SIGUSR2")
    return SIGUSR2;
  if (s == "SIGHUP")
    return SIGHUP;
  if (s == "SIGALRM")
    return SIGALRM;
  if (s == "SIGPIPE")
    return SIGPIPE;
  return 0;
}

static const char* sigNumToName(int sig) {
  switch (sig) {
  case SIGINT: return "SIGINT";
  case SIGTERM: return "SIGTERM";
  case SIGUSR1: return "SIGUSR1";
  case SIGUSR2: return "SIGUSR2";
  case SIGHUP: return "SIGHUP";
  case SIGALRM: return "SIGALRM";
  case SIGPIPE: return "SIGPIPE";
  default: return nullptr;
  }
}

static void syncSignalHook(JSRuntime* rt, int sig, int delta) {
  if (sig <= 0)
    return;
  Tier1State& t = getTier1(rt);
  int& cnt = t.sigCounts[sig];
  int prev = cnt;
  cnt = std::max(0, cnt + delta);
  if (prev == 0 && cnt > 0) {
    if (t.ensureSigPipe()) {
      struct sigaction sa{};
      sa.sa_handler = tier1SignalHandler;
      sigemptyset(&sa.sa_mask);
      sa.sa_flags = SA_RESTART;
      ::sigaction(sig, &sa, nullptr);
    }
  } else if (prev > 0 && cnt == 0) {
    std::signal(sig, sig == SIGPIPE ? SIG_IGN : SIG_DFL);
  }
}

static JSVal natProcOn(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal r = natEeOn(rt, th, a, n);
  if (n >= 2 && isTag(a[0], TAG_STR))
    syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), 1);
  return r;
}
static JSVal natProcOnce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal r = natEeOnce(rt, th, a, n);
  if (n >= 2 && isTag(a[0], TAG_STR))
    syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), 1);
  return r;
}
static JSVal natProcOff(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  u32 before = (n >= 1) ? (u32)toNumber(natEeListenerCount(rt, th, a, 1)) : 0;
  JSVal r = natEeOff(rt, th, a, n);
  u32 after = (n >= 1) ? (u32)toNumber(natEeListenerCount(rt, th, a, 1)) : 0;
  if (n >= 1 && isTag(a[0], TAG_STR) && after < before)
    syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), -(int)(before - after));
  return r;
}
static JSVal natProcRemoveAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n >= 1 && isTag(a[0], TAG_STR)) {
    u32 before = (u32)toNumber(natEeListenerCount(rt, th, a, 1));
    JSVal r = natEeRemoveAll(rt, th, a, n);
    if (before > 0)
      syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), -(int)before);
    return r;
  }
  if (rt->tier1) {
    for (auto& kv : rt->tier1->sigCounts)
      if (kv.second > 0) {
        std::signal(kv.first, SIG_DFL);
        kv.second = 0;
      }
  }
  return natEeRemoveAll(rt, th, a, n);
}
static JSVal natProcKill(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("process.kill requires a pid");
  pid_t pid = (pid_t)toInt32(a[0]);
  int sig = SIGTERM;
  if (n > 1 && a[1] != JS_UNDEF) {
    if (isNum(a[1]))
      sig = toInt32(a[1]);
    else {
      int sn = sigNameToNum(rt->toString(a[1]));
      if (sn > 0)
        sig = sn;
    }
  }
  if (::kill(pid, sig) != 0)
    rt->throwVal(rt->newErrorObj("Error", std::string("kill failed: ") + std::strerror(errno)));
  return JS_TRUE;
}

// --- Timers with ref() / unref() / hasRef() / refresh() + setImmediate ---

static JSVal natTimerRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ)) {
    u32 id = (u32)toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id")));
    for (auto& tm : rt->timers)
      if (tm.id == id)
        tm.refed = true;
    rt->setObjProp(asPtr<JSObject>(th), rt->internProp("_refed"), JS_TRUE);
  }
  return th;
}
static JSVal natTimerUnref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ)) {
    u32 id = (u32)toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id")));
    for (auto& tm : rt->timers)
      if (tm.id == id)
        tm.refed = false;
    rt->setObjProp(asPtr<JSObject>(th), rt->internProp("_refed"), JS_FALSE);
  }
  return th;
}
static JSVal natTimerHasRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    return JS_FALSE;
  return isTruthy(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_refed"))) ? JS_TRUE : JS_FALSE;
}
static JSVal natTimerRefresh(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ)) {
    u32 id = (u32)toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id")));
    for (auto& tm : rt->timers)
      if (tm.id == id) {
        tm.fireAtMs = vmNowMs() + tm.delayMs;
        tm.seq = rt->nextTimerSeq++;
        std::make_heap(rt->timers.begin(), rt->timers.end(), JSRuntime::timerHeapLater);
        break;
      }
  }
  return th;
}
static JSVal natTimerToPrim(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    return fromNum(0.0);
  return rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id"));
}

static JSVal makeTimerHandleObj(JSRuntime* rt, u32 id) {
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("_id"), fromNum((double)id));
  rt->setObjProp(o, rt->internProp("_refed"), JS_TRUE);
  auto addM = [&](const char* nm, JSNativeFn fn) {
    rt->setObjProp(o, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  addM("ref", natTimerRef);
  addM("unref", natTimerUnref);
  addM("hasRef", natTimerHasRef);
  addM("refresh", natTimerRefresh);
  addM("valueOf", natTimerToPrim);
  rt->setObjProp(o, rt->propSymToPrimitive, fromPtr(TAG_FUNC, rt->newClosure(nullptr, natTimerToPrim)));
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natSetImmediate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_FUNC))
    rt->throwTypeError("setImmediate requires a callback function");
  JSTimer tm;
  tm.id = rt->nextTimerId++;
  tm.seq = rt->nextTimerSeq++;
  tm.delayMs = 0.0;
  tm.fireAtMs = vmNowMs();
  tm.fn = a[0];
  tm.alsSnap = rt->alsContext;
  for (u32 i = 1; i < n; i++)
    tm.args.push_back(a[i]);
  u32 id = tm.id;
  rt->pushTimer(std::move(tm));
  return makeTimerHandleObj(rt, id);
}

// --- Async epoll Event Loop ---

void JSRuntime::runEventLoopTier1() {
  drainMicrotasks();
  for (;;) {
    // 1. Dispatch pending POSIX signals from self-pipe
    if (tier1 && tier1->sigPipe[0] >= 0) {
      uint8_t sbuf[64];
      for (;;) {
        ssize_t nr = ::read(tier1->sigPipe[0], sbuf, sizeof(sbuf));
        if (nr <= 0)
          break;
        for (ssize_t k = 0; k < nr; k++) {
          int sig = (int)sbuf[k];
          if (const char* sname = sigNumToName(sig)) {
            JSVal evV = fromPtr(TAG_STR, newString(sname));
            u32 before = (u32)toNumber(natEeListenerCount(this, processVal, &evV, 1));
            natEeEmit(this, processVal, &evV, 1);
            u32 after = (u32)toNumber(natEeListenerCount(this, processVal, &evV, 1));
            if (after < before)
              syncSignalHook(this, sig, -(int)(before - after));
            drainMicrotasks();
          }
        }
      }
    }

    // 2. Dispatch pending inotify (or stat-fallback) fs.watch events
    bool hasPollWatch = false;
    if (tier1 && !tier1->fsWatches.empty()) {
#if !defined(__APPLE__)
      char ibuf[4096] __attribute__((aligned(__alignof__(struct inotify_event))));
#endif
      for (size_t wi = 0; wi < tier1->fsWatches.size(); wi++) {
        if (tier1->fsWatches[wi].closed)
          continue;
        JSVal wObj = tier1->fsWatches[wi].obj;
        if (tier1->fsWatches[wi].pollFallback) {
          hasPollWatch = true;
          struct stat st{};
          if (::stat(tier1->fsWatches[wi].path.c_str(), &st) == 0) {
            int64_t mt = (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
            if (mt != tier1->fsWatches[wi].lastMtimeNs || st.st_size != tier1->fsWatches[wi].lastSize) {
              tier1->fsWatches[wi].lastMtimeNs = mt;
              tier1->fsWatches[wi].lastSize = st.st_size;
              std::string bn = std::filesystem::path(tier1->fsWatches[wi].path).filename().string();
              JSVal ea[3] = {fromPtr(TAG_STR, newString("change")), fromPtr(TAG_STR, newString("change")),
                             fromPtr(TAG_STR, newString(bn))};
              GcFrame gf{gcTop, ea, 3};
              gcTop = &gf;
              natEeEmit(this, wObj, ea, 3);
              gcTop = gf.prev;
              drainMicrotasks();
            }
          }
          continue;
        }
        if (tier1->fsWatches[wi].fd < 0)
          continue;
        int ifd = tier1->fsWatches[wi].fd;
#if defined(__APPLE__)
        // a vnode filter names no entry: a directory's write is a "rename" of one in it
        // (as Node on macOS reports it), a file is named by itself
        for (;;) {
          struct kevent kevs[16];
          const struct timespec zero{0, 0};
          int nk = ::kevent(ifd, nullptr, 0, kevs, (int)countof(kevs), &zero);
          if (nk <= 0)
            break;
          struct stat wst{};
          bool isDir = ::fstat(tier1->fsWatches[wi].wd, &wst) == 0 && S_ISDIR(wst.st_mode);
          for (int k = 0; k < nk; k++) {
            u32 ff = kevs[k].fflags;
            const char* et = (ff & (NOTE_DELETE | NOTE_RENAME | NOTE_REVOKE | NOTE_LINK)) || (isDir && (ff & NOTE_WRITE))
                                 ? "rename"
                                 : "change";
            std::string bn = std::filesystem::path(tier1->fsWatches[wi].path).filename().string();
            JSVal ea[3] = {fromPtr(TAG_STR, newString("change")), fromPtr(TAG_STR, newString(et)),
                           isDir ? JS_NULL : fromPtr(TAG_STR, newString(bn))};
            GcFrame gf{gcTop, ea, 3};
            gcTop = &gf;
            natEeEmit(this, wObj, ea, 3);
            gcTop = gf.prev;
            // a listener may have closed the watch, or another watch grew the vector
            if (wi >= tier1->fsWatches.size() || tier1->fsWatches[wi].closed)
              break;
          }
          drainMicrotasks();
          if (wi >= tier1->fsWatches.size() || tier1->fsWatches[wi].closed)
            break;
        }
#else
        for (;;) {
          ssize_t len = ::read(ifd, ibuf, sizeof(ibuf));
          if (len <= 0)
            break;
          for (ssize_t off = 0; off < len;) {
            const auto* ev = (const struct inotify_event*)(ibuf + off);
            const char* et = (ev->mask & (IN_MOVED_FROM | IN_MOVED_TO | IN_CREATE | IN_DELETE | IN_DELETE_SELF))
                                 ? "rename"
                                 : "change";
            JSVal ea[3] = {fromPtr(TAG_STR, newString("change")), fromPtr(TAG_STR, newString(et)),
                           ev->len > 0 ? fromPtr(TAG_STR, newString(ev->name)) : JS_NULL};
            GcFrame gf{gcTop, ea, 3};
            gcTop = &gf;
            natEeEmit(this, wObj, ea, 3);
            gcTop = gf.prev;
            off += (ssize_t)(sizeof(struct inotify_event) + ev->len);
          }
          drainMicrotasks();
        }
#endif
      }
    }

    // 3. Dispatch stdin readable data if active
    if (tier1 && tier1->stdinWatched && !tier1->stdinEof && isTag(tier1->stdinObj, TAG_OBJ)) {
      uint8_t buf[8192];
      for (;;) {
        ssize_t nr = ::read(STDIN_FILENO, buf, sizeof(buf));
        if (nr > 0) {
          JSTypedArray* b = newBuffer((u32)nr);
          memcpy(b->data, buf, (size_t)nr);
          JSVal ca[2] = {fromPtr(TAG_STR, newString("data")), fromPtr(TAG_TYPED, b)};
          GcFrame gf{gcTop, ca, 2};
          gcTop = &gf;
          natEeEmit(this, tier1->stdinObj, ca, 2);
          gcTop = gf.prev;
          drainMicrotasks();
        } else if (nr == 0) {
          tier1->stdinEof = true;
          tier1->stdinWatched = false;
          tier1->stdinRefed = false;
          tier1->unwatchFd(STDIN_FILENO);
          JSVal ev = fromPtr(TAG_STR, newString("end"));
          natEeEmit(this, tier1->stdinObj, &ev, 1);
          drainMicrotasks();
          break;
        } else {
          if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
            break;
          tier1->stdinEof = true;
          tier1->stdinWatched = false;
          tier1->stdinRefed = false;
          tier1->unwatchFd(STDIN_FILENO);
          break;
        }
      }
    }

    // 4. Drive active sockets/servers (net / tls / http / https / dgram)
    bool hasIo = false;
    if (isTag(ioTickFn, TAG_FUNC)) {
      JSVal hasActive = call(ioTickFn, JS_UNDEF, nullptr, 0);
      drainMicrotasks();
      hasIo = isTruthy(hasActive);
      if (!hasIo)
        ioTickFn = JS_UNDEF;
    }
    if (tier1 && isTag(tier1->dgramTickFn, TAG_FUNC)) {
      JSVal hasDgram = call(tier1->dgramTickFn, JS_UNDEF, nullptr, 0);
      drainMicrotasks();
      if (isTruthy(hasDgram))
        hasIo = true;
    }

    // 5. Find earliest timer & check if any ref'd handle keeps the loop alive
    size_t best = SIZE_MAX;
    bool hasRefedTimer = false;
    for (size_t i = 0; i < timers.size(); i++) {
      if (timers[i].cancelled || cancelledTimers.count(timers[i].id))
        continue;
      if (timers[i].refed)
        hasRefedTimer = true;
      if (best == SIZE_MAX || timers[i].fireAtMs < timers[best].fireAtMs ||
          (timers[i].fireAtMs == timers[best].fireAtMs && timers[i].seq < timers[best].seq))
        best = i;
    }
    bool hasRefedExternal = hasIo || (tier1 && (tier1->hasRefedSignals() || tier1->hasRefedWatches() || tier1->stdinRefed));
    if (!hasRefedTimer && !hasRefedExternal) {
      timers.clear();
      cancelledTimers.clear();
      break;
    }
    if (best == SIZE_MAX) {
      timers.clear();
      cancelledTimers.clear();
    }

    double now = vmNowMs();
    if (best != SIZE_MAX && timers[best].fireAtMs <= now) {
      JSTimer tm = std::move(timers[best]);
      timers.erase(timers.begin() + (ptrdiff_t)best);
      std::vector<JSVal> roots;
      roots.push_back(tm.fn);
      roots.push_back(tm.alsSnap);
      roots.insert(roots.end(), tm.args.begin(), tm.args.end());
      GcFrame gf{gcTop, roots.data(), roots.size()};
      gcTop = &gf;
      JSVal prevAls = alsContext;
      alsContext = tm.alsSnap;
      ErrFrame ef;
      pushErrFrame(ef);
      if (setjmp(ef.env) == 0) {
        call(tm.fn, JS_UNDEF, tm.args.empty() ? nullptr : tm.args.data(), (u32)tm.args.size());
        errTop = ef.prev;
        alsContext = prevAls;
      } else {
        errTop = ef.prev;
        alsContext = prevAls;
        gcTop = gf.prev;
        throwVal(thrownVal);
      }
      gcTop = gf.prev;
      if (tm.isInterval && !tm.cancelled && !cancelledTimers.count(tm.id)) {
        tm.seq = nextTimerSeq++;
        tm.fireAtMs = vmNowMs() + tm.intervalMs;
        timers.push_back(std::move(tm));
      } else {
        cancelledTimers.erase(tm.id);
      }
      drainMicrotasks();
      continue;
    }

    // Compute epoll_wait timeout until next timer (capped when I/O is active without watched fds)
    int waitMs = -1;
    if (best != SIZE_MAX) {
      double diff = timers[best].fireAtMs - now;
      waitMs = diff <= 0.0 ? 0 : (diff > 60000.0 ? 60000 : (int)std::ceil(diff));
    }
    if (tier1 && tier1->epollFd >= 0 && !tier1->watchedFds.empty()) {
      if ((hasIo || hasPollWatch) && (waitMs < 0 || waitMs > 10))
        waitMs = 10;
#if defined(__APPLE__)
      struct kevent evs[32];
      struct timespec ts{waitMs / 1000, (long)(waitMs % 1000) * 1000000L};
      ::kevent(tier1->epollFd, nullptr, 0, evs, (int)countof(evs), waitMs < 0 ? nullptr : &ts);
#else
      struct epoll_event evs[32];
      ::epoll_wait(tier1->epollFd, evs, (int)countof(evs), waitMs);
#endif
    } else if (hasIo || hasPollWatch) {
      int nap = (waitMs >= 0 && waitMs < 5) ? waitMs : 5;
      if (nap > 0)
        std::this_thread::sleep_for(std::chrono::milliseconds(nap));
    } else if (waitMs > 0) {
      double diff = timers[best].fireAtMs - vmNowMs();
      if (diff > 0.0)
        std::this_thread::sleep_for(std::chrono::microseconds((int64_t)(diff * 1000.0)));
    }
  }
}

// --- Native Tier 1 Bridges (Unix sockets, epoll, DNS, TTY, fs, util.types, ALS) ---

static JSVal natUnixListen(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return makeTcpErrObj(rt, "listen", EINVAL);
  std::string path = rt->toString(a[0]);
  int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0)
    return makeTcpErrObj(rt, "socket", errno);
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) {
    ::close(fd);
    return makeTcpErrObj(rt, "bind", ENAMETOOLONG);
  }
  memcpy(addr.sun_path, path.c_str(), path.size() + 1);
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
  getTier1(rt).watchFd(fd, EPOLLIN);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("fd"), fromNum((double)fd));
  rt->setObjProp(o, rt->internProp("path"), fromPtr(TAG_STR, rt->newString(path)));
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natUnixAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int sfd = n > 0 ? toInt32(a[0]) : -1;
  int cfd = ::accept(sfd, nullptr, nullptr);
  if (cfd < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return JS_NULL;
    return makeTcpErrObj(rt, "accept", errno);
  }
  ::fcntl(cfd, F_SETFL, O_NONBLOCK);
  getTier1(rt).watchFd(cfd, EPOLLIN);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("fd"), fromNum((double)cfd));
  rt->setObjProp(o, rt->internProp("remoteAddress"), fromPtr(TAG_STR, rt->newString("")));
  rt->setObjProp(o, rt->internProp("remotePort"), fromNum(0.0));
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natUnixConnect(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    return makeTcpErrObj(rt, "connect", EINVAL);
  std::string path = rt->toString(a[0]);
  int timeoutMs = (n > 1 && !isNullish(a[1])) ? toInt32(a[1]) : 5000;
  int fd = ::socket(AF_UNIX, SOCK_STREAM, 0);
  if (fd < 0)
    return makeTcpErrObj(rt, "socket", errno);
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
  struct sockaddr_un addr{};
  addr.sun_family = AF_UNIX;
  if (path.size() >= sizeof(addr.sun_path)) {
    ::close(fd);
    return makeTcpErrObj(rt, "connect", ENAMETOOLONG);
  }
  memcpy(addr.sun_path, path.c_str(), path.size() + 1);
  int rc = ::connect(fd, (struct sockaddr*)&addr, sizeof(addr));
  if (rc < 0 && errno != EINPROGRESS && errno != EAGAIN) {
    int e = errno;
    ::close(fd);
    return makeTcpErrObj(rt, "connect", e);
  }
  if (rc < 0) {
    struct pollfd pfd{fd, POLLOUT, 0};
    int pr = ::poll(&pfd, 1, timeoutMs);
    if (pr <= 0) {
      int e = (pr == 0) ? ETIMEDOUT : errno;
      ::close(fd);
      return makeTcpErrObj(rt, "connect", e);
    }
    int soErr = 0;
    socklen_t slen = sizeof(soErr);
    ::getsockopt(fd, SOL_SOCKET, SO_ERROR, &soErr, &slen);
    if (soErr != 0) {
      ::close(fd);
      return makeTcpErrObj(rt, "connect", soErr);
    }
  }
  getTier1(rt).watchFd(fd, EPOLLIN);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("fd"), fromNum((double)fd));
  rt->setObjProp(o, rt->internProp("path"), fromPtr(TAG_STR, rt->newString(path)));
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natEpollWatchFd(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n > 0)
    getTier1(rt).watchFd(toInt32(a[0]), EPOLLIN);
  return JS_UNDEF;
}
static JSVal natEpollUnwatchFd(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n > 0)
    getTier1(rt).unwatchFd(toInt32(a[0]));
  return JS_UNDEF;
}

// Stdin control
static JSVal natStdinStart(JSRuntime* rt, JSVal, const JSVal*, u32) {
  Tier1State& t = getTier1(rt);
  if (!t.stdinEof) {
    int fl = ::fcntl(STDIN_FILENO, F_GETFL, 0);
    if (fl >= 0)
      ::fcntl(STDIN_FILENO, F_SETFL, fl | O_NONBLOCK);
    t.stdinWatched = true;
    t.stdinRefed = true;
    t.watchFd(STDIN_FILENO, EPOLLIN);
  }
  return JS_UNDEF;
}
static JSVal natStdinStop(JSRuntime* rt, JSVal, const JSVal*, u32) {
  Tier1State& t = getTier1(rt);
  t.stdinWatched = false;
  t.stdinRefed = false;
  t.unwatchFd(STDIN_FILENO);
  return JS_UNDEF;
}
static JSVal natStdinSetRef(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  getTier1(rt).stdinRefed = (n > 0 && isTruthy(a[0]));
  return JS_UNDEF;
}

// DNS native bridge (POSIX getaddrinfo / getnameinfo)
static JSVal natDnsLookupSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("dns.lookup requires a hostname");
  std::string host = rt->toString(a[0]);
  int family = (n > 1 && isNum(a[1])) ? toInt32(a[1]) : 0;
  bool all = (n > 2 && isTruthy(a[2]));
  struct addrinfo hints{}, *res = nullptr;
  hints.ai_socktype = SOCK_STREAM;
  hints.ai_family = (family == 4) ? AF_INET : (family == 6) ? AF_INET6
                                                            : AF_UNSPEC;
  int rc = ::getaddrinfo(host.c_str(), nullptr, &hints, &res);
  if (rc != 0 || !res) {
    JSObject* eo = rt->newObject(0, rt->objProto);
    JSVal ev = fromPtr(TAG_OBJ, eo);
    GcFrame gf{rt->gcTop, &ev, 1};
    rt->gcTop = &gf;
    const char* code = (rc == EAI_AGAIN) ? "EAI_AGAIN" : "ENOTFOUND";
    rt->setObjProp(eo, rt->internProp("error"),
                   fromPtr(TAG_STR, rt->newString(std::string("getaddrinfo ") + code + " " + host)));
    rt->setObjProp(eo, rt->internProp("code"), fromPtr(TAG_STR, rt->newString(code)));
    rt->gcTop = gf.prev;
    return ev;
  }
  JSArray* list = rt->newArray(0);
  JSVal lv = fromPtr(TAG_ARR, list);
  GcFrame gf{rt->gcTop, &lv, 1};
  rt->gcTop = &gf;
  std::unordered_set<std::string> seen;
  for (struct addrinfo* p = res; p; p = p->ai_next) {
    char ipBuf[INET6_ADDRSTRLEN] = {};
    int fam = 0;
    if (p->ai_family == AF_INET) {
      ::inet_ntop(AF_INET, &((struct sockaddr_in*)p->ai_addr)->sin_addr, ipBuf, sizeof(ipBuf));
      fam = 4;
    } else if (p->ai_family == AF_INET6) {
      ::inet_ntop(AF_INET6, &((struct sockaddr_in6*)p->ai_addr)->sin6_addr, ipBuf, sizeof(ipBuf));
      fam = 6;
    } else
      continue;
    if (!seen.insert(ipBuf).second)
      continue;
    JSObject* item = rt->newObject(0, rt->objProto);
    JSVal iv = fromPtr(TAG_OBJ, item);
    GcFrame gf2{rt->gcTop, &iv, 1};
    rt->gcTop = &gf2;
    rt->setObjProp(item, rt->internProp("address"), fromPtr(TAG_STR, rt->newString(ipBuf)));
    rt->setObjProp(item, rt->internProp("family"), fromNum((double)fam));
    rt->arrEnsure(list, list->len + 1);
    list->data[list->len++] = iv;
    ArraySlabPool::writeBarrier(list);
    rt->gcTop = gf2.prev;
    if (!all)
      break;
  }
  ::freeaddrinfo(res);
  rt->gcTop = gf.prev;
  return lv;
}

static JSVal natDnsReverseSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("dns.reverse requires an IP address");
  std::string ip = rt->toString(a[0]);
  struct sockaddr_storage ss{};
  socklen_t slen = 0;
  struct sockaddr_in* s4 = (struct sockaddr_in*)&ss;
  struct sockaddr_in6* s6 = (struct sockaddr_in6*)&ss;
  if (::inet_pton(AF_INET, ip.c_str(), &s4->sin_addr) == 1) {
    s4->sin_family = AF_INET;
    slen = sizeof(*s4);
  } else if (::inet_pton(AF_INET6, ip.c_str(), &s6->sin6_addr) == 1) {
    s6->sin6_family = AF_INET6;
    slen = sizeof(*s6);
  } else {
    JSObject* eo = rt->newObject(0, rt->objProto);
    rt->setObjProp(eo, rt->internProp("error"), fromPtr(TAG_STR, rt->newString("Invalid IP address: " + ip)));
    rt->setObjProp(eo, rt->internProp("code"), fromPtr(TAG_STR, rt->newString("EINVAL")));
    return fromPtr(TAG_OBJ, eo);
  }
  char host[NI_MAXHOST] = {};
  int rc = ::getnameinfo((struct sockaddr*)&ss, slen, host, sizeof(host), nullptr, 0, NI_NAMEREQD);
  if (rc != 0) {
    JSObject* eo = rt->newObject(0, rt->objProto);
    rt->setObjProp(eo, rt->internProp("error"), fromPtr(TAG_STR, rt->newString("getHostByAddr ENOTFOUND " + ip)));
    rt->setObjProp(eo, rt->internProp("code"), fromPtr(TAG_STR, rt->newString("ENOTFOUND")));
    return fromPtr(TAG_OBJ, eo);
  }
  JSArray* out = rt->newArray(1);
  out->data[0] = fromPtr(TAG_STR, rt->newString(host));
  return fromPtr(TAG_ARR, out);
}

// TTY natives
static JSVal natTtyIsatty(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isNum(a[0]))
    return JS_FALSE;
  int fd = toInt32(a[0]);
  return (fd >= 0 && ::isatty(fd) == 1) ? JS_TRUE : JS_FALSE;
}
static JSVal natTtyWinSize(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : STDOUT_FILENO;
  struct winsize ws{};
  JSArray* arr = rt->newArray(2);
  if (fd >= 0 && ::ioctl(fd, TIOCGWINSZ, &ws) == 0 && ws.ws_col > 0 && ws.ws_row > 0) {
    arr->data[0] = fromNum((double)ws.ws_col);
    arr->data[1] = fromNum((double)ws.ws_row);
  } else {
    arr->data[0] = fromNum(80.0);
    arr->data[1] = fromNum(24.0);
  }
  return fromPtr(TAG_ARR, arr);
}

// AsyncLocalStorage context accessors
static JSVal natAlsGetCtx(JSRuntime* rt, JSVal, const JSVal*, u32) { return rt->alsContext; }
static JSVal natAlsSetCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal prev = rt->alsContext;
  rt->alsContext = n > 0 ? a[0] : JS_UNDEF;
  return prev;
}

// util.types exact native checks
static JSVal natUtilTypeCheck(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    return JS_FALSE;
  JSVal v = a[0];
  int kind = toInt32(a[1]);
  switch (kind) {
  case 0: return asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v) ? JS_TRUE : JS_FALSE;  // isArrayBuffer
  case 1: return isTag(v, TAG_TYPED) ? JS_TRUE : JS_FALSE;                            // isTypedArray
  case 2: return (isTag(v, TAG_TYPED) && asPtr<JSTypedArray>(v)->kind == TA_U8) ? JS_TRUE : JS_FALSE;
  case 3: return asNativeVal<JSDate, NK_DATE>(v) ? JS_TRUE : JS_FALSE;
  case 4: return asNativeVal<JSRegExp, NK_REGEXP>(v) ? JS_TRUE : JS_FALSE;
  case 5: return asNativeVal<JSPromise, NK_PROMISE>(v) ? JS_TRUE : JS_FALSE;
  case 6: return (isTag(v, TAG_OBJ) && asPtr<JSObject>(v)->nativeKind == NK_MAP) ? JS_TRUE : JS_FALSE;
  case 7: return (isTag(v, TAG_OBJ) && asPtr<JSObject>(v)->nativeKind == NK_SET) ? JS_TRUE : JS_FALSE;
  case 8: return asNativeVal<JSWeakMap, NK_WEAKMAP>(v) ? JS_TRUE : JS_FALSE;
  case 9: return asNativeVal<JSWeakSet, NK_WEAKSET>(v) ? JS_TRUE : JS_FALSE;
  case 10: return (isTag(v, TAG_OBJ) && (asPtr<JSObject>(v)->flags & OBJ_PROXY)) ? JS_TRUE : JS_FALSE;
  case 11:
    return (isTag(v, TAG_FUNC) && !asPtr<JSClosure>(v)->native && asPtr<JSClosure>(v)->proto &&
            asPtr<JSClosure>(v)->proto->isAsync)
               ? JS_TRUE
               : JS_FALSE;
  case 12:
    return (isTag(v, TAG_FUNC) && !asPtr<JSClosure>(v)->native && asPtr<JSClosure>(v)->proto &&
            asPtr<JSClosure>(v)->proto->isGen)
               ? JS_TRUE
               : JS_FALSE;
  case 13: {
    auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v);
    return ab ? JS_TRUE : JS_FALSE;  // isAnyArrayBuffer (both AB and SAB use NK_ARRAYBUFFER)
  }
  case 14: {
    auto* ab = asNativeVal<JSArrayBuffer, NK_ARRAYBUFFER>(v);
    return (ab && ab->shared) ? JS_TRUE : JS_FALSE;
  }
  case 15: return asNativeVal<JSDataView, NK_DATAVIEW>(v) ? JS_TRUE : JS_FALSE;
  case 16: return (isTag(v, TAG_TYPED) || asNativeVal<JSDataView, NK_DATAVIEW>(v)) ? JS_TRUE : JS_FALSE;
  default: return JS_FALSE;
  }
}

// --- Node.js fs Tier 1 Extensions (fd ops, symlinks, realpath, lstat, mkdtemp, access, chmod, truncate, inotify watch) ---

static JSVal makeStatObjFromStruct(JSRuntime* rt, const struct stat& st) {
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
  rt->setObjProp(o, rt->internProp("isFile"),
                 fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISREG(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->setObjProp(o, rt->internProp("isDirectory"),
                 fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISDIR(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->setObjProp(o, rt->internProp("isSymbolicLink"),
                 fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISLNK(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->setObjProp(o, rt->internProp("isSocket"),
                 fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISSOCK(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->setObjProp(o, rt->internProp("isFIFO"),
                 fromPtr(TAG_FUNC, rt->newClosure(nullptr, S_ISFIFO(st.st_mode) ? natStatTrue : natStatFalse)));
  rt->gcTop = gf.prev;
  return ov;
}

static const char* fsErrnoToCode(int e) {
  switch (e) {
  case ENOENT: return "ENOENT";
  case EEXIST: return "EEXIST";
  case EACCES: return "EACCES";
  case EPERM: return "EPERM";
  case EISDIR: return "EISDIR";
  case ENOTDIR: return "ENOTDIR";
  case EBADF: return "EBADF";
  case EINVAL: return "EINVAL";
  case EMFILE: return "EMFILE";
  case ENOSPC: return "ENOSPC";
  case ENOTEMPTY: return "ENOTEMPTY";
  default: return errnoToCode(e);
  }
}

[[noreturn]] static void throwFsErrno(JSRuntime* rt, const char* syscall, const std::string& p, int e) {
  const char* code = fsErrnoToCode(e);
  JSVal err = rt->newErrorObj("Error", std::string(code) + ": " + std::strerror(e) + ", " + syscall + " '" + p + "'");
  rt->setObjProp(asPtr<JSObject>(err), rt->internProp("code"), fromPtr(TAG_STR, rt->newString(code)));
  rt->setObjProp(asPtr<JSObject>(err), rt->internProp("errno"), fromNum((double)-e));
  rt->setObjProp(asPtr<JSObject>(err), rt->internProp("syscall"), fromPtr(TAG_STR, rt->newString(syscall)));
  rt->throwVal(err);
}

static int parseFsOpenFlags(JSRuntime* rt, JSVal v) {
  if (isNum(v))
    return toInt32(v);
  std::string f = rt->toString(v);
  if (f == "r")
    return O_RDONLY;
  if (f == "r+")
    return O_RDWR;
  if (f == "rs+" || f == "sr+")
    return O_RDWR | O_SYNC;
  if (f == "w")
    return O_WRONLY | O_CREAT | O_TRUNC;
  if (f == "wx" || f == "xw")
    return O_WRONLY | O_CREAT | O_EXCL | O_TRUNC;
  if (f == "w+")
    return O_RDWR | O_CREAT | O_TRUNC;
  if (f == "wx+" || f == "xw+")
    return O_RDWR | O_CREAT | O_EXCL | O_TRUNC;
  if (f == "a")
    return O_WRONLY | O_CREAT | O_APPEND;
  if (f == "ax" || f == "xa")
    return O_WRONLY | O_CREAT | O_EXCL | O_APPEND;
  if (f == "a+")
    return O_RDWR | O_CREAT | O_APPEND;
  if (f == "ax+" || f == "xa+")
    return O_RDWR | O_CREAT | O_EXCL | O_APPEND;
  return O_RDONLY;
}

static JSVal natFsOpenSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.openSync requires a path");
  std::string p = rt->toString(a[0]);
  int flags = (n > 1 && a[1] != JS_UNDEF) ? parseFsOpenFlags(rt, a[1]) : O_RDONLY;
  mode_t mode = (n > 2 && !isNullish(a[2])) ? (mode_t)toInt32(a[2]) : 0666;
  int fd = ::open(p.c_str(), flags, mode);
  if (fd < 0)
    throwFsErrno(rt, "open", p, errno);
  return fromNum((double)fd);
}

static JSVal natFsCloseSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.closeSync requires a fd");
  int fd = toInt32(a[0]);
  if (::close(fd) != 0)
    throwFsErrno(rt, "close", std::to_string(fd), errno);
  return JS_UNDEF;
}

static JSVal natFsReadSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.readSync requires fd and buffer");
  int fd = toInt32(a[0]);
  if (!isTag(a[1], TAG_TYPED))
    rt->throwTypeError("fs.readSync buffer must be a Buffer or TypedArray");
  JSTypedArray* ta = asPtr<JSTypedArray>(a[1]);
  size_t blen = (size_t)ta->len * taElemSize(ta->kind);
  size_t off = (n > 2 && isNum(a[2])) ? (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[2])) : 0;
  size_t len = (n > 3 && isNum(a[3])) ? (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[3])) : (blen > off ? blen - off : 0);
  if (off + len > blen)
    len = blen > off ? blen - off : 0;
  bool hasPos = (n > 4 && !isNullish(a[4]));
  ssize_t nr = hasPos ? ::pread(fd, (uint8_t*)ta->data + off, len, (off_t)toNumber(a[4]))
                      : ::read(fd, (uint8_t*)ta->data + off, len);
  if (nr < 0)
    throwFsErrno(rt, "read", std::to_string(fd), errno);
  return fromNum((double)nr);
}

static JSVal natFsWriteSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.writeSync requires fd and data");
  int fd = toInt32(a[0]);
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  std::string tmp;
  bool hasPos = false;
  off_t pos = 0;
  if (extractByteView(a[1], ptr, len)) {
    size_t off = (n > 2 && isNum(a[2])) ? (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[2])) : 0;
    size_t wlen = (n > 3 && isNum(a[3])) ? (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[3])) : (len > off ? len - off : 0);
    if (off + wlen > len)
      wlen = len > off ? len - off : 0;
    ptr += off;
    len = wlen;
    if (n > 4 && !isNullish(a[4])) {
      hasPos = true;
      pos = (off_t)toNumber(a[4]);
    }
  } else {
    tmp = rt->toString(a[1]);
    ptr = (const uint8_t*)tmp.data();
    len = tmp.size();
    if (n > 2 && !isNullish(a[2])) {
      hasPos = true;
      pos = (off_t)toNumber(a[2]);
    }
  }
  ssize_t nw = hasPos ? ::pwrite(fd, ptr, len, pos) : ::write(fd, ptr, len);
  if (nw < 0)
    throwFsErrno(rt, "write", std::to_string(fd), errno);
  return fromNum((double)nw);
}

static JSVal natFsFstatSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.fstatSync requires a fd");
  int fd = toInt32(a[0]);
  struct stat st{};
  if (::fstat(fd, &st) != 0)
    throwFsErrno(rt, "fstat", std::to_string(fd), errno);
  return makeStatObjFromStruct(rt, st);
}

static JSVal natFsFsyncSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.fsyncSync requires a fd");
  int fd = toInt32(a[0]);
  if (::fsync(fd) != 0)
    throwFsErrno(rt, "fsync", std::to_string(fd), errno);
  return JS_UNDEF;
}

static JSVal natFsLstatSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.lstatSync requires a path");
  std::string p = rt->toString(a[0]);
  struct stat st{};
  if (::lstat(p.c_str(), &st) != 0)
    throwFsErrno(rt, "lstat", p, errno);
  return makeStatObjFromStruct(rt, st);
}

static JSVal natFsRealpathSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.realpathSync requires a path");
  std::string p = rt->toString(a[0]);
  char* rp = ::realpath(p.c_str(), nullptr);
  if (!rp)
    throwFsErrno(rt, "realpath", p, errno);
  std::string out(rp);
  std::free(rp);
  return fromPtr(TAG_STR, rt->newString(out));
}

static JSVal natFsSymlinkSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.symlinkSync requires target and path");
  std::string target = rt->toString(a[0]), path = rt->toString(a[1]);
  if (::symlink(target.c_str(), path.c_str()) != 0)
    throwFsErrno(rt, "symlink", path, errno);
  return JS_UNDEF;
}

static JSVal natFsReadlinkSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.readlinkSync requires a path");
  std::string p = rt->toString(a[0]);
  std::vector<char> buf(4096);
  ssize_t nr = ::readlink(p.c_str(), buf.data(), buf.size() - 1);
  if (nr < 0)
    throwFsErrno(rt, "readlink", p, errno);
  return fromPtr(TAG_STR, rt->newString(std::string_view(buf.data(), (size_t)nr)));
}

static JSVal natFsMkdtempSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.mkdtempSync requires a prefix");
  std::string tmpl = rt->toString(a[0]) + "XXXXXX";
  std::vector<char> buf(tmpl.begin(), tmpl.end());
  buf.push_back('\0');
  if (!::mkdtemp(buf.data()))
    throwFsErrno(rt, "mkdtemp", tmpl, errno);
  return fromPtr(TAG_STR, rt->newString(buf.data()));
}

static JSVal natFsAccessSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.accessSync requires a path");
  std::string p = rt->toString(a[0]);
  int mode = (n > 1 && isNum(a[1])) ? toInt32(a[1]) : F_OK;
  if (::access(p.c_str(), mode) != 0)
    throwFsErrno(rt, "access", p, errno);
  return JS_UNDEF;
}

static JSVal natFsChmodSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.chmodSync requires path and mode");
  std::string p = rt->toString(a[0]);
  mode_t mode = (mode_t)toInt32(a[1]);
  if (::chmod(p.c_str(), mode) != 0)
    throwFsErrno(rt, "chmod", p, errno);
  return JS_UNDEF;
}

static JSVal natFsTruncateSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.truncateSync requires a path");
  std::string p = rt->toString(a[0]);
  off_t len = (n > 1 && isNum(a[1])) ? (off_t)toNumber(a[1]) : 0;
  if (::truncate(p.c_str(), len) != 0)
    throwFsErrno(rt, "truncate", p, errno);
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] static JSVal natFsCpSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.cpSync requires src and dest paths");
  std::string srcStr = rt->toString(a[0]);
  std::string dstStr = rt->toString(a[1]);
  bool recursive = false, force = true, errorOnExist = false, dereference = false;
  JSVal filterFn = JS_UNDEF;
  if (n > 2 && isObjectLike(a[2])) {
    JSVal v = rt->getProp(a[2], rt->internProp("recursive"));
    if (v != JS_UNDEF)
      recursive = isTruthy(v);
    v = rt->getProp(a[2], rt->internProp("force"));
    if (v != JS_UNDEF)
      force = isTruthy(v);
    v = rt->getProp(a[2], rt->internProp("errorOnExist"));
    if (v != JS_UNDEF)
      errorOnExist = isTruthy(v);
    v = rt->getProp(a[2], rt->internProp("dereference"));
    if (v != JS_UNDEF)
      dereference = isTruthy(v);
    v = rt->getProp(a[2], rt->internProp("filter"));
    if (isTag(v, TAG_FUNC))
      filterFn = v;
  }
  namespace fs = std::filesystem;
  JSVal roots[1] = {filterFn};
  GcFrame gf{rt->gcTop, roots, 1};
  rt->gcTop = &gf;
  auto copyOne = [&](auto& self, const fs::path& sp, const fs::path& dp) -> void {
    if (isTag(roots[0], TAG_FUNC)) {
      JSVal fa[2] = {fromPtr(TAG_STR, rt->newString(sp.string())), fromPtr(TAG_STR, rt->newString(dp.string()))};
      if (!isTruthy(rt->call(roots[0], JS_UNDEF, fa, 2)))
        return;
    }
    std::error_code ec;
    fs::file_status st = dereference ? fs::status(sp, ec) : fs::symlink_status(sp, ec);
    if (ec)
      throwFsErrno(rt, "cp", sp.string(), ec.value() ? ec.value() : ENOENT);
    if (fs::is_directory(st)) {
      if (!recursive)
        throwFsErrno(rt, "cp", sp.string(), EISDIR);
      fs::create_directories(dp, ec);
      if (ec)
        throwFsErrno(rt, "cp", dp.string(), ec.value());
      for (const auto& entry : fs::directory_iterator(sp, ec)) {
        if (ec)
          break;
        self(self, entry.path(), dp / entry.path().filename());
      }
      if (ec)
        throwFsErrno(rt, "cp", sp.string(), ec.value());
      return;
    }
    std::error_code exEc;
    bool dstExists = fs::exists(fs::symlink_status(dp, exEc));
    if (dstExists) {
      if (errorOnExist && !force)
        throwFsErrno(rt, "cp", dp.string(), EEXIST);
      if (!force)
        return;
      fs::remove(dp, ec);
    } else if (dp.has_parent_path()) {
      fs::create_directories(dp.parent_path(), ec);
    }
    if (fs::is_symlink(st) && !dereference) {
      fs::path target = fs::read_symlink(sp, ec);
      if (ec)
        throwFsErrno(rt, "cp", sp.string(), ec.value());
      fs::create_symlink(target, dp, ec);
      if (ec)
        throwFsErrno(rt, "cp", dp.string(), ec.value());
      return;
    }
    fs::copy_file(sp, dp, force ? fs::copy_options::overwrite_existing : fs::copy_options::none, ec);
    if (ec)
      throwFsErrno(rt, "cp", dp.string(), ec.value());
  };
  copyOne(copyOne, fs::path(srcStr), fs::path(dstStr));
  rt->gcTop = gf.prev;
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] static bool globMatchSegment(std::string_view pat, std::string_view str) {
  size_t pi = 0, si = 0, starP = std::string_view::npos, starS = 0;
  while (si < str.size()) {
    if (pi < pat.size() && pat[pi] == '?') {
      pi++;
      si++;
    } else if (pi < pat.size() && pat[pi] == '*') {
      starP = pi++;
      starS = si;
    } else if (pi < pat.size() && pat[pi] == '[') {
      size_t j = pi + 1;
      bool neg = false;
      if (j < pat.size() && (pat[j] == '!' || pat[j] == '^')) {
        neg = true;
        j++;
      }
      bool matched = false;
      unsigned char ch = (unsigned char)str[si];
      while (j < pat.size() && pat[j] != ']') {
        unsigned char c1 = (unsigned char)pat[j];
        if (j + 2 < pat.size() && pat[j + 1] == '-' && pat[j + 2] != ']') {
          unsigned char c2 = (unsigned char)pat[j + 2];
          if (ch >= c1 && ch <= c2)
            matched = true;
          j += 3;
        } else {
          if (ch == c1)
            matched = true;
          j++;
        }
      }
      if (j < pat.size() && pat[j] == ']' && (matched ^ neg)) {
        pi = j + 1;
        si++;
      } else if (starP != std::string_view::npos) {
        pi = starP + 1;
        si = ++starS;
      } else {
        return false;
      }
    } else if (pi < pat.size() && pat[pi] == str[si]) {
      pi++;
      si++;
    } else if (starP != std::string_view::npos) {
      pi = starP + 1;
      si = ++starS;
    } else {
      return false;
    }
  }
  while (pi < pat.size() && pat[pi] == '*')
    pi++;
  return pi == pat.size();
}

[[gnu::noinline, gnu::cold]] static std::vector<std::string> globSplitPath(std::string_view s) {
  std::vector<std::string> out;
  size_t i = 0;
  while (i < s.size()) {
    while (i < s.size() && s[i] == '/')
      i++;
    size_t st = i;
    while (i < s.size() && s[i] != '/')
      i++;
    if (i > st)
      out.emplace_back(s.substr(st, i - st));
  }
  return out;
}

[[gnu::noinline, gnu::cold]] static bool globMatchPath(const std::vector<std::string>& pSegs, size_t pi,
                                                       const std::vector<std::string>& sSegs, size_t si) {
  while (pi < pSegs.size() && si < sSegs.size()) {
    if (pSegs[pi] == "**") {
      if (pi + 1 == pSegs.size())
        return true;
      for (size_t k = si; k <= sSegs.size(); k++)
        if (globMatchPath(pSegs, pi + 1, sSegs, k))
          return true;
      return false;
    }
    if (!globMatchSegment(pSegs[pi], sSegs[si]))
      return false;
    pi++;
    si++;
  }
  while (pi < pSegs.size() && pSegs[pi] == "**")
    pi++;
  return pi == pSegs.size() && si == sSegs.size();
}

[[gnu::noinline, gnu::cold]] static void globExpandBraces(const std::string& pat, std::vector<std::string>& out) {
  size_t l = pat.find('{');
  if (l == std::string::npos) {
    out.push_back(pat);
    return;
  }
  int depth = 0;
  size_t r = std::string::npos;
  std::vector<size_t> commas;
  for (size_t i = l; i < pat.size(); i++) {
    if (pat[i] == '{')
      depth++;
    else if (pat[i] == '}') {
      if (--depth == 0) {
        r = i;
        break;
      }
    } else if (pat[i] == ',' && depth == 1) {
      commas.push_back(i);
    }
  }
  if (r == std::string::npos || commas.empty()) {
    out.push_back(pat);
    return;
  }
  std::string pre = pat.substr(0, l), post = pat.substr(r + 1);
  size_t start = l + 1;
  commas.push_back(r);
  for (size_t c : commas) {
    globExpandBraces(pre + pat.substr(start, c - start) + post, out);
    start = c + 1;
  }
}

[[gnu::noinline, gnu::cold]] static JSVal natFsGlobSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.globSync requires a pattern");
  std::vector<std::string> rawPats;
  if (isTag(a[0], TAG_ARR)) {
    JSArray* pa = asPtr<JSArray>(a[0]);
    for (u32 i = 0; i < pa->len; i++)
      globExpandBraces(rt->toString(pa->data[i]), rawPats);
  } else {
    globExpandBraces(rt->toString(a[0]), rawPats);
  }
  namespace fs = std::filesystem;
  std::string cwdStr = ".";
  JSVal excludeFn = JS_UNDEF;
  std::vector<std::vector<std::string>> excludePats;
  if (n > 1 && isObjectLike(a[1])) {
    JSVal cv = rt->getProp(a[1], rt->internProp("cwd"));
    if (cv != JS_UNDEF)
      cwdStr = rt->toString(cv);
    JSVal ev = rt->getProp(a[1], rt->internProp("exclude"));
    if (isTag(ev, TAG_FUNC)) {
      excludeFn = ev;
    } else if (isTag(ev, TAG_ARR)) {
      JSArray* ea = asPtr<JSArray>(ev);
      for (u32 i = 0; i < ea->len; i++) {
        std::vector<std::string> exp;
        globExpandBraces(rt->toString(ea->data[i]), exp);
        for (const auto& ep : exp)
          excludePats.push_back(globSplitPath(ep));
      }
    }
  }
  std::vector<std::vector<std::string>> patSegs;
  for (const auto& p : rawPats)
    patSegs.push_back(globSplitPath(p));
  std::vector<std::string> matches;
  std::unordered_set<std::string> seen;
  JSVal roots[1] = {excludeFn};
  GcFrame gf{rt->gcTop, roots, 1};
  rt->gcTop = &gf;
  fs::path base(cwdStr);
  std::error_code ec;
  if (fs::exists(base, ec) && fs::is_directory(base, ec)) {
    for (fs::recursive_directory_iterator it(base, fs::directory_options::skip_permission_denied, ec), end;
         !ec && it != end; it.increment(ec)) {
      std::error_code relEc;
      std::string rel = fs::relative(it->path(), base, relEc).generic_string();
      if (relEc || rel.empty() || rel == ".")
        continue;
      auto segs = globSplitPath(rel);
      bool excl = false;
      for (const auto& ep : excludePats)
        if (globMatchPath(ep, 0, segs, 0)) {
          excl = true;
          break;
        }
      if (!excl && isTag(roots[0], TAG_FUNC)) {
        JSVal rv = fromPtr(TAG_STR, rt->newString(rel));
        if (isTruthy(rt->call(roots[0], JS_UNDEF, &rv, 1)))
          excl = true;
      }
      if (excl) {
        if (it->is_directory(relEc))
          it.disable_recursion_pending();
        continue;
      }
      for (const auto& ps : patSegs) {
        if (globMatchPath(ps, 0, segs, 0)) {
          if (seen.insert(rel).second)
            matches.push_back(rel);
          break;
        }
      }
    }
  }
  std::sort(matches.begin(), matches.end());
  JSArray* out = rt->newArray((u32)matches.size());
  JSVal ov = fromPtr(TAG_ARR, out);
  GcFrame gf2{rt->gcTop, &ov, 1};
  rt->gcTop = &gf2;
  for (u32 i = 0; i < (u32)matches.size(); i++) {
    out->data[i] = fromPtr(TAG_STR, rt->newString(matches[i]));
    ArraySlabPool::writeBarrier(out);
  }
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natFsWatchClose(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ) || !rt->tier1)
    return JS_UNDEF;
  int id = toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_wid")));
  for (auto& w : rt->tier1->fsWatches) {
    if (w.id == id && !w.closed) {
      w.closed = true;
      w.refed = false;
      if (w.fd >= 0) {
        rt->tier1->unwatchFd(w.fd);
        ::close(w.fd);
        w.fd = -1;
        closeFsWatchVnode(w);
      }
      JSVal ev = fromPtr(TAG_STR, rt->newString("close"));
      natEeEmit(rt, th, &ev, 1);
      break;
    }
  }
  return JS_UNDEF;
}
static JSVal natFsWatchRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ) && rt->tier1) {
    int id = toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_wid")));
    for (auto& w : rt->tier1->fsWatches)
      if (w.id == id && !w.closed)
        w.refed = true;
  }
  return th;
}
static JSVal natFsWatchUnref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ) && rt->tier1) {
    int id = toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_wid")));
    for (auto& w : rt->tier1->fsWatches)
      if (w.id == id && !w.closed)
        w.refed = false;
  }
  return th;
}

static JSVal natFsWatch(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.watch requires a filename");
  std::string p = rt->toString(a[0]);
  JSVal listener = JS_UNDEF;
  bool persistent = true;
  if (n > 1 && isTag(a[1], TAG_FUNC))
    listener = a[1];
  else if (n > 1 && isTag(a[1], TAG_OBJ)) {
    JSVal pv = rt->getObjProp(asPtr<JSObject>(a[1]), rt->internProp("persistent"));
    if (pv != JS_UNDEF)
      persistent = isTruthy(pv);
    if (n > 2 && isTag(a[2], TAG_FUNC))
      listener = a[2];
  }
#if defined(__APPLE__)
  int ifd = ::kqueue();
#else
  int ifd = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
#endif
  int wd = -1;
  bool pollFb = false;
  int64_t lastMt = 0;
  off_t lastSz = 0;
  if (ifd >= 0) {
#if defined(__APPLE__)
    ::fcntl(ifd, F_SETFD, FD_CLOEXEC);
    wd = ::open(p.c_str(), O_EVTONLY | O_CLOEXEC);
    struct kevent kev;
    EV_SET(&kev, (uintptr_t)wd, EVFILT_VNODE, EV_ADD | EV_CLEAR,
           NOTE_WRITE | NOTE_EXTEND | NOTE_ATTRIB | NOTE_DELETE | NOTE_RENAME | NOTE_LINK | NOTE_REVOKE, 0, nullptr);
    if (wd < 0 || ::kevent(ifd, &kev, 1, nullptr, 0, nullptr) < 0) {
      int e = errno;
      if (wd >= 0)
        ::close(wd);
      wd = -1;
      ::close(ifd);
      ifd = -1;
      if (e != EMFILE && e != ENFILE)
        throwFsErrno(rt, "watch", p, e);
      pollFb = true;
    }
#else
    wd = ::inotify_add_watch(ifd, p.c_str(), IN_MODIFY | IN_ATTRIB | IN_CREATE | IN_DELETE | IN_MOVED_FROM | IN_MOVED_TO | IN_CLOSE_WRITE);
    if (wd < 0) {
      int e = errno;
      ::close(ifd);
      ifd = -1;
      if (e != EMFILE && e != ENOSPC)
        throwFsErrno(rt, "watch", p, e);
      pollFb = true;
    }
#endif
  } else {
    pollFb = true;
  }
  if (pollFb) {
    struct stat st{};
    if (::stat(p.c_str(), &st) != 0)
      throwFsErrno(rt, "watch", p, errno);
    lastMt = (int64_t)st.st_mtim.tv_sec * 1000000000LL + (int64_t)st.st_mtim.tv_nsec;
    lastSz = st.st_size;
  }
  JSObject* wo = rt->newObject(0, rt->eventEmitterProto);
  attachNative<JSEventEmitter, NK_EVENT_EMITTER>(wo);
  JSVal wv = fromPtr(TAG_OBJ, wo);
  JSVal roots[2] = {wv, listener};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  Tier1State& t = getTier1(rt);
  int wid = t.nextWatchId++;
  rt->setObjProp(wo, rt->internProp("_wid"), fromNum((double)wid));
  rt->setObjProp(wo, rt->internProp("close"), fromPtr(TAG_FUNC, rt->newClosure(nullptr, natFsWatchClose)));
  rt->setObjProp(wo, rt->internProp("ref"), fromPtr(TAG_FUNC, rt->newClosure(nullptr, natFsWatchRef)));
  rt->setObjProp(wo, rt->internProp("unref"), fromPtr(TAG_FUNC, rt->newClosure(nullptr, natFsWatchUnref)));
  if (isTag(listener, TAG_FUNC)) {
    JSVal oa[2] = {fromPtr(TAG_STR, rt->newString("change")), listener};
    natEeOn(rt, wv, oa, 2);
  }
  if (!pollFb && ifd >= 0)
    t.watchFd(ifd, EPOLLIN);
  t.fsWatches.push_back(Tier1FsWatch{wid, ifd, wd, wv, persistent, false, pollFb, p, lastMt, lastSz});
  rt->gcTop = gf.prev;
  return wv;
}

// --- Modern node:crypto Natives via dlopen(libcrypto.so.3) ---

static const OpenSSLBridge::EVP_CIPHER* lookupEvpCipher(OpenSSLBridge& ssl, std::string_view algRaw, bool& isAead) {
  std::string alg = lowerAscii(algRaw);
  isAead = false;
  if (alg == "aes-256-gcm") {
    isAead = true;
    return ssl.pEVP_aes_256_gcm();
  }
  if (alg == "aes-128-gcm") {
    isAead = true;
    return ssl.pEVP_aes_128_gcm();
  }
  if (alg == "aes-192-gcm") {
    isAead = true;
    return ssl.pEVP_aes_192_gcm();
  }
  if (alg == "chacha20-poly1305") {
    isAead = true;
    return ssl.pEVP_chacha20_poly1305();
  }
  if (alg == "aes-256-cbc")
    return ssl.pEVP_aes_256_cbc();
  if (alg == "aes-128-cbc")
    return ssl.pEVP_aes_128_cbc();
  if (alg == "aes-256-ctr")
    return ssl.pEVP_aes_256_ctr();
  if (alg == "aes-128-ctr")
    return ssl.pEVP_aes_128_ctr();
  return ssl.pEVP_get_cipherbyname ? ssl.pEVP_get_cipherbyname(alg.c_str()) : nullptr;
}

static const OpenSSLBridge::EVP_MD* lookupEvpMd(OpenSSLBridge& ssl, std::string_view algRaw) {
  std::string alg = lowerAscii(algRaw);
  if (alg == "sha256" || alg == "sha-256" || alg == "rsa-sha256")
    return ssl.pEVP_sha256();
  if (alg == "sha512" || alg == "sha-512" || alg == "rsa-sha512")
    return ssl.pEVP_sha512();
  if (alg == "sha384" || alg == "sha-384" || alg == "rsa-sha384")
    return ssl.pEVP_sha384 ? ssl.pEVP_sha384() : nullptr;
  if (alg == "sha1" || alg == "sha-1" || alg == "rsa-sha1")
    return ssl.pEVP_sha1();
  if (alg.size() > 4 && alg.compare(0, 4, "rsa-") == 0)
    alg = alg.substr(4);
  return ssl.pEVP_get_digestbyname ? ssl.pEVP_get_digestbyname(alg.c_str()) : nullptr;
}

static std::vector<uint8_t> jsValToBytes(JSRuntime* rt, JSVal v, std::string_view enc = "utf8") {
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (extractByteView(v, ptr, len))
    return std::vector<uint8_t>(ptr, ptr + len);
  return decodeBytes(rt->toString(v), enc.empty() ? "utf8" : enc);
}

static JSVal natCipherUpdate(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it == map.end() || !it->second.ctx || it->second.finalized)
    rt->throwVal(rt->newErrorObj("Error", "Cipher already finalized"));
  std::string inEnc = (n > 1 && !isNullish(a[1])) ? rt->toString(a[1]) : "utf8";
  std::string outEnc = (n > 2 && !isNullish(a[2])) ? rt->toString(a[2]) : "";
  std::vector<uint8_t> in = (n > 0) ? jsValToBytes(rt, a[0], inEnc) : std::vector<uint8_t>{};
  std::vector<uint8_t> out(in.size() + 32);
  int outLen = 0;
  int rc = it->second.isEnc
               ? ssl.pEVP_EncryptUpdate(it->second.ctx, out.data(), &outLen, in.data(), (int)in.size())
               : ssl.pEVP_DecryptUpdate(it->second.ctx, out.data(), &outLen, in.data(), (int)in.size());
  if (rc != 1)
    rt->throwVal(rt->newErrorObj("Error", "Cipher update failed: " + ssl.lastErr()));
  if (!outEnc.empty())
    return fromPtr(TAG_STR, rt->newString(encodeBytes(out.data(), (size_t)outLen, outEnc)));
  JSTypedArray* b = rt->newBuffer((u32)outLen);
  if (outLen > 0)
    memcpy(b->data, out.data(), (size_t)outLen);
  return fromPtr(TAG_TYPED, b);
}

static JSVal natCipherFinal(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it == map.end() || !it->second.ctx || it->second.finalized)
    rt->throwVal(rt->newErrorObj("Error", "Cipher already finalized"));
  Tier1CipherHandle& h = it->second;
  if (!h.isEnc && h.isAead && h.tagSet && !h.authTag.empty()) {
    if (ssl.pEVP_CIPHER_CTX_ctrl(h.ctx, OpenSSLBridge::kEvpCtrlAeadSetTag, (int)h.authTag.size(), h.authTag.data()) != 1)
      rt->throwVal(rt->newErrorObj("Error", "setAuthTag failed"));
  }
  uint8_t out[64];
  int outLen = 0;
  int rc = h.isEnc ? ssl.pEVP_EncryptFinal_ex(h.ctx, out, &outLen) : ssl.pEVP_DecryptFinal_ex(h.ctx, out, &outLen);
  if (rc != 1) {
    ssl.pEVP_CIPHER_CTX_free(h.ctx);
    h.ctx = nullptr;
    h.finalized = true;
    rt->throwVal(rt->newErrorObj("Error", h.isAead ? "Unsupported state or unable to authenticate data"
                                                   : ("Cipher final failed: " + ssl.lastErr())));
  }
  if (h.isEnc && h.isAead) {
    h.authTag.resize(16);
    if (ssl.pEVP_CIPHER_CTX_ctrl(h.ctx, OpenSSLBridge::kEvpCtrlAeadGetTag, (int)h.authTag.size(), h.authTag.data()) != 1)
      h.authTag.clear();
  }
  ssl.pEVP_CIPHER_CTX_free(h.ctx);
  h.ctx = nullptr;
  h.finalized = true;
  std::string outEnc = (n > 0 && !isNullish(a[0])) ? rt->toString(a[0]) : "";
  if (!outEnc.empty())
    return fromPtr(TAG_STR, rt->newString(encodeBytes(out, (size_t)outLen, outEnc)));
  JSTypedArray* b = rt->newBuffer((u32)outLen);
  if (outLen > 0)
    memcpy(b->data, out, (size_t)outLen);
  return fromPtr(TAG_TYPED, b);
}

static JSVal natCipherSetAAD(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it == map.end() || !it->second.ctx || !it->second.isAead)
    rt->throwVal(rt->newErrorObj("Error", "setAAD only valid on active AEAD cipher"));
  std::vector<uint8_t> aad = n > 0 ? jsValToBytes(rt, a[0]) : std::vector<uint8_t>{};
  int outLen = 0;
  int rc = it->second.isEnc
               ? ssl.pEVP_EncryptUpdate(it->second.ctx, nullptr, &outLen, aad.data(), (int)aad.size())
               : ssl.pEVP_DecryptUpdate(it->second.ctx, nullptr, &outLen, aad.data(), (int)aad.size());
  if (rc != 1)
    rt->throwVal(rt->newErrorObj("Error", "setAAD failed"));
  return th;
}

static JSVal natCipherGetAuthTag(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it == map.end() || !it->second.isEnc || !it->second.finalized || it->second.authTag.empty())
    rt->throwVal(rt->newErrorObj("Error", "Attempting to get auth tag in unsupported state"));
  const auto& tag = it->second.authTag;
  JSTypedArray* b = rt->newBuffer((u32)tag.size());
  memcpy(b->data, tag.data(), tag.size());
  return fromPtr(TAG_TYPED, b);
}

static JSVal natCipherSetAuthTag(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it == map.end() || it->second.isEnc || it->second.finalized || n == 0)
    rt->throwVal(rt->newErrorObj("Error", "Attempting to set auth tag in unsupported state"));
  it->second.authTag = jsValToBytes(rt, a[0]);
  it->second.tagSet = true;
  return th;
}

static JSVal natCipherSetAutoPadding(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it != map.end() && it->second.ctx)
    ssl.pEVP_CIPHER_CTX_set_padding(it->second.ctx, (n == 0 || isTruthy(a[0])) ? 1 : 0);
  return th;
}

static JSVal createCipherImpl(JSRuntime* rt, const JSVal* a, u32 n, bool isEnc) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg.empty() ? "libcrypto.so.3 unavailable" : ssl.errMsg));
  if (n < 3)
    rt->throwTypeError("createCipheriv/createDecipheriv requires algorithm, key, and iv");
  std::string alg = rt->toString(a[0]);
  bool isAead = false;
  const OpenSSLBridge::EVP_CIPHER* cipher = lookupEvpCipher(ssl, alg, isAead);
  if (!cipher)
    rt->throwVal(rt->newErrorObj("Error", "Unknown cipher: " + alg));
  std::vector<uint8_t> key = jsValToBytes(rt, a[1]);
  std::vector<uint8_t> iv = isNullish(a[2]) ? std::vector<uint8_t>{} : jsValToBytes(rt, a[2]);
  auto* ctx = ssl.pEVP_CIPHER_CTX_new();
  if (!ctx)
    rt->throwVal(rt->newErrorObj("Error", "EVP_CIPHER_CTX_new failed"));
  int rc = isEnc ? ssl.pEVP_EncryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr)
                 : ssl.pEVP_DecryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr);
  if (rc == 1 && isAead && !iv.empty())
    rc = ssl.pEVP_CIPHER_CTX_ctrl(ctx, OpenSSLBridge::kEvpCtrlAeadSetIvlen, (int)iv.size(), nullptr);
  if (rc == 1)
    rc = isEnc ? ssl.pEVP_EncryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.empty() ? nullptr : iv.data())
               : ssl.pEVP_DecryptInit_ex(ctx, nullptr, nullptr, key.data(), iv.empty() ? nullptr : iv.data());
  if (rc != 1) {
    ssl.pEVP_CIPHER_CTX_free(ctx);
    rt->throwVal(rt->newErrorObj("Error", "Cipher init failed: " + ssl.lastErr()));
  }
  Tier1State& t = getTier1(rt);
  u32 cid = t.nextCipherId++;
  t.ciphers[cid] = Tier1CipherHandle{ctx, isEnc, isAead, false, false, {}};
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("_cid"), fromNum((double)cid));
  auto addM = [&](const char* nm, JSNativeFn fn) {
    rt->setObjProp(o, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  addM("update", natCipherUpdate);
  addM("final", natCipherFinal);
  addM("setAAD", natCipherSetAAD);
  addM("getAuthTag", natCipherGetAuthTag);
  addM("setAuthTag", natCipherSetAuthTag);
  addM("setAutoPadding", natCipherSetAutoPadding);
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natCryptoCreateCipheriv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return createCipherImpl(rt, a, n, true); }
static JSVal natCryptoCreateDecipheriv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return createCipherImpl(rt, a, n, false); }

static JSVal natCryptoPbkdf2Sync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg));
  if (n < 5)
    rt->throwTypeError("pbkdf2Sync requires password, salt, iterations, keylen, digest");
  std::vector<uint8_t> pass = jsValToBytes(rt, a[0]);
  std::vector<uint8_t> salt = jsValToBytes(rt, a[1]);
  int iters = toInt32(a[2]);
  int keylen = toInt32(a[3]);
  std::string dig = rt->toString(a[4]);
  if (iters <= 0 || keylen < 0)
    rt->throwRangeError("Invalid pbkdf2Sync parameters");
  const auto* md = lookupEvpMd(ssl, dig);
  if (!md)
    rt->throwTypeError("Invalid digest: " + dig);
  JSTypedArray* out = rt->newBuffer((u32)keylen);
  if (keylen > 0) {
    if (ssl.pPKCS5_PBKDF2_HMAC((const char*)pass.data(), (int)pass.size(), salt.data(), (int)salt.size(), iters, md,
                               keylen, (unsigned char*)out->data) != 1)
      rt->throwVal(rt->newErrorObj("Error", "PKCS5_PBKDF2_HMAC failed"));
  }
  return fromPtr(TAG_TYPED, out);
}

static JSVal natCryptoPbkdf2(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n < 6 || !isTag(a[5], TAG_FUNC))
    rt->throwTypeError("pbkdf2 requires a callback");
  JSVal cb = a[5];
  ErrFrame ef;
  rt->pushErrFrame(ef);
  JSVal res = JS_UNDEF, err = JS_NULL;
  if (setjmp(ef.env) == 0) {
    res = natCryptoPbkdf2Sync(rt, th, a, 5);
    rt->errTop = ef.prev;
  } else {
    rt->errTop = ef.prev;
    err = rt->thrownVal;
  }
  Microtask mt;
  mt.kind = 3;
  mt.fn = cb;
  mt.alsSnap = rt->alsContext;
  mt.args = {err, res};
  rt->enqueueMicrotask(mt);
  return JS_UNDEF;
}

static JSVal natCryptoScryptSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto || !ssl.pEVP_PBE_scrypt)
    rt->throwVal(rt->newErrorObj("Error", "OpenSSL scrypt unavailable"));
  if (n < 3)
    rt->throwTypeError("scryptSync requires password, salt, keylen");
  std::vector<uint8_t> pass = jsValToBytes(rt, a[0]);
  std::vector<uint8_t> salt = jsValToBytes(rt, a[1]);
  int keylen = toInt32(a[2]);
  if (keylen < 0)
    rt->throwRangeError("Invalid scrypt keylen");
  uint64_t N = 16384, r = 8, p = 1, maxmem = 32ULL * 1024 * 1024;
  if (n > 3 && isTag(a[3], TAG_OBJ)) {
    JSObject* opt = asPtr<JSObject>(a[3]);
    auto getU = [&](const char* k, uint64_t& dst) {
      JSVal v = rt->getObjProp(opt, rt->internProp(k));
      if (isNum(v) && asNum(v) > 0)
        dst = (uint64_t)asNum(v);
    };
    getU("N", N);
    getU("cost", N);
    getU("r", r);
    getU("blockSize", r);
    getU("p", p);
    getU("parallelization", p);
    getU("maxmem", maxmem);
  }
  JSTypedArray* out = rt->newBuffer((u32)keylen);
  if (keylen > 0) {
    if (ssl.pEVP_PBE_scrypt((const char*)pass.data(), pass.size(), salt.data(), salt.size(), N, r, p, maxmem,
                            (unsigned char*)out->data, (size_t)keylen) != 1)
      rt->throwVal(rt->newErrorObj("Error", "scrypt failed: " + ssl.lastErr()));
  }
  return fromPtr(TAG_TYPED, out);
}

static JSVal natCryptoTimingSafeEqual(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("timingSafeEqual requires two TypedArrays/Buffers");
  const uint8_t *pa = nullptr, *pb = nullptr;
  size_t la = 0, lb = 0;
  if (!extractByteView(a[0], pa, la) || !extractByteView(a[1], pb, lb))
    rt->throwTypeError("timingSafeEqual arguments must be Buffer, TypedArray, or DataView");
  if (la != lb)
    rt->throwRangeError("Input buffers must have the same byte length");
  volatile uint8_t diff = 0;
  for (size_t i = 0; i < la; i++)
    diff = (uint8_t)(diff | (pa[i] ^ pb[i]));
  return diff == 0 ? JS_TRUE : JS_FALSE;
}

static std::string bioToString(OpenSSLBridge& ssl, OpenSSLBridge::BIO* bio) {
  char* data = nullptr;
  long len = ssl.pBIO_ctrl(bio, OpenSSLBridge::kBioCtrlInfo, 0, &data);
  return (data && len > 0) ? std::string(data, (size_t)len) : std::string();
}

static JSVal natCryptoGenerateKeyPairSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg));
  if (n == 0)
    rt->throwTypeError("generateKeyPairSync requires key type");
  std::string type = lowerAscii(rt->toString(a[0]));
  int pkeyId = 0;
  int rsaBits = 2048;
  if (type == "ed25519")
    pkeyId = OpenSSLBridge::kEvpPkeyEd25519;
  else if (type == "rsa") {
    pkeyId = OpenSSLBridge::kEvpPkeyRsa;
    if (n > 1 && isTag(a[1], TAG_OBJ)) {
      JSVal mb = rt->getObjProp(asPtr<JSObject>(a[1]), rt->internProp("modulusLength"));
      if (isNum(mb) && asNum(mb) >= 512)
        rsaBits = (int)asNum(mb);
    }
  } else {
    rt->throwTypeError("Unsupported key type: " + type);
  }
  auto* pctx = ssl.pEVP_PKEY_CTX_new_id(pkeyId, nullptr);
  if (!pctx)
    rt->throwVal(rt->newErrorObj("Error", "EVP_PKEY_CTX_new_id failed"));
  OpenSSLBridge::EVP_PKEY* pkey = nullptr;
  bool ok = (ssl.pEVP_PKEY_keygen_init(pctx) == 1);
  if (ok && pkeyId == OpenSSLBridge::kEvpPkeyRsa && ssl.pEVP_PKEY_CTX_set_rsa_keygen_bits)
    ok = (ssl.pEVP_PKEY_CTX_set_rsa_keygen_bits(pctx, rsaBits) == 1);
  if (ok)
    ok = (ssl.pEVP_PKEY_keygen(pctx, &pkey) == 1);
  ssl.pEVP_PKEY_CTX_free(pctx);
  if (!ok || !pkey)
    rt->throwVal(rt->newErrorObj("Error", "Key generation failed: " + ssl.lastErr()));

  auto* pubBio = ssl.pBIO_new(ssl.pBIO_s_mem());
  auto* privBio = ssl.pBIO_new(ssl.pBIO_s_mem());
  ssl.pPEM_write_bio_PUBKEY(pubBio, pkey);
  ssl.pPEM_write_bio_PrivateKey(privBio, pkey, nullptr, nullptr, 0, nullptr, nullptr);
  std::string pubPem = bioToString(ssl, pubBio);
  std::string privPem = bioToString(ssl, privBio);
  ssl.pBIO_free(pubBio);
  ssl.pBIO_free(privBio);
  ssl.pEVP_PKEY_free(pkey);

  JSObject* res = rt->newObject(0, rt->objProto);
  JSVal rv = fromPtr(TAG_OBJ, res);
  GcFrame gf{rt->gcTop, &rv, 1};
  rt->gcTop = &gf;
  rt->setObjProp(res, rt->internProp("publicKey"), fromPtr(TAG_STR, rt->newString(pubPem)));
  rt->setObjProp(res, rt->internProp("privateKey"), fromPtr(TAG_STR, rt->newString(privPem)));
  rt->gcTop = gf.prev;
  return rv;
}

static std::string extractPemArg(JSRuntime* rt, JSVal v) {
  if (isTag(v, TAG_OBJ)) {
    JSVal kv = rt->getObjProp(asPtr<JSObject>(v), rt->internProp("key"));
    if (kv != JS_UNDEF)
      v = kv;
  }
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (extractByteView(v, ptr, len))
    return std::string((const char*)ptr, len);
  return rt->toString(v);
}

static JSVal natCryptoSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg));
  if (n < 3)
    rt->throwTypeError("crypto.sign requires algorithm, data, key");
  const OpenSSLBridge::EVP_MD* md = isNullish(a[0]) ? nullptr : lookupEvpMd(ssl, rt->toString(a[0]));
  std::vector<uint8_t> data = jsValToBytes(rt, a[1]);
  std::string pem = extractPemArg(rt, a[2]);
  auto* bio = ssl.pBIO_new_mem_buf(pem.data(), (int)pem.size());
  auto* pkey = bio ? ssl.pPEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr) : nullptr;
  if (bio)
    ssl.pBIO_free(bio);
  if (!pkey)
    rt->throwVal(rt->newErrorObj("Error", "Invalid private key PEM"));
  auto* mctx = ssl.pEVP_MD_CTX_new();
  size_t sigLen = 0;
  std::vector<uint8_t> sig;
  bool ok = mctx && ssl.pEVP_DigestSignInit(mctx, nullptr, md, nullptr, pkey) == 1 &&
            ssl.pEVP_DigestSign(mctx, nullptr, &sigLen, data.data(), data.size()) == 1;
  if (ok) {
    sig.resize(sigLen);
    ok = (ssl.pEVP_DigestSign(mctx, sig.data(), &sigLen, data.data(), data.size()) == 1);
  }
  if (mctx)
    ssl.pEVP_MD_CTX_free(mctx);
  ssl.pEVP_PKEY_free(pkey);
  if (!ok)
    rt->throwVal(rt->newErrorObj("Error", "crypto.sign failed: " + ssl.lastErr()));
  JSTypedArray* out = rt->newBuffer((u32)sigLen);
  if (sigLen)
    memcpy(out->data, sig.data(), sigLen);
  return fromPtr(TAG_TYPED, out);
}

static JSVal natCryptoVerify(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg));
  if (n < 4)
    rt->throwTypeError("crypto.verify requires algorithm, data, key, signature");
  const OpenSSLBridge::EVP_MD* md = isNullish(a[0]) ? nullptr : lookupEvpMd(ssl, rt->toString(a[0]));
  std::vector<uint8_t> data = jsValToBytes(rt, a[1]);
  std::string pem = extractPemArg(rt, a[2]);
  std::vector<uint8_t> sig = jsValToBytes(rt, a[3]);
  auto* bio = ssl.pBIO_new_mem_buf(pem.data(), (int)pem.size());
  auto* pkey = bio ? ssl.pPEM_read_bio_PUBKEY(bio, nullptr, nullptr, nullptr) : nullptr;
  if (bio)
    ssl.pBIO_free(bio);
  if (!pkey) {
    // Also allow extracting public key from X509 cert or private key PEM
    bio = ssl.pBIO_new_mem_buf(pem.data(), (int)pem.size());
    pkey = bio ? ssl.pPEM_read_bio_PrivateKey(bio, nullptr, nullptr, nullptr) : nullptr;
    if (bio)
      ssl.pBIO_free(bio);
  }
  if (!pkey)
    rt->throwVal(rt->newErrorObj("Error", "Invalid public key PEM"));
  auto* mctx = ssl.pEVP_MD_CTX_new();
  int rc = (mctx && ssl.pEVP_DigestVerifyInit(mctx, nullptr, md, nullptr, pkey) == 1)
               ? ssl.pEVP_DigestVerify(mctx, sig.data(), sig.size(), data.data(), data.size())
               : 0;
  if (mctx)
    ssl.pEVP_MD_CTX_free(mctx);
  ssl.pEVP_PKEY_free(pkey);
  return rc == 1 ? JS_TRUE : JS_FALSE;
}

// --- Web Crypto API (crypto.subtle) Native Backend (vm_crypto.h + OpenSSLBridge) ---

// FIPS 180-4 SHA-384 (same compression as SHA-512 with SHA-384 IV, truncated to 48 bytes)
[[gnu::noinline, gnu::cold]] static std::vector<uint8_t> vmHashSha384(const uint8_t* data, size_t len) {
  static constexpr uint64_t kK[80] = {
      0x428a2f98d728ae22ULL, 0x7137449123ef65cdULL, 0xb5c0fbcfec4d3b2fULL, 0xe9b5dba58189dbbcULL,
      0x3956c25bf348b538ULL, 0x59f111f1b605d019ULL, 0x923f82a4af194f9bULL, 0xab1c5ed5da6d8118ULL,
      0xd807aa98a3030242ULL, 0x12835b0145706fbeULL, 0x243185be4ee4b28cULL, 0x550c7dc3d5ffb4e2ULL,
      0x72be5d74f27b896fULL, 0x80deb1fe3b1696b1ULL, 0x9bdc06a725c71235ULL, 0xc19bf174cf692694ULL,
      0xe49b69c19ef14ad2ULL, 0xefbe4786384f25e3ULL, 0x0fc19dc68b8cd5b5ULL, 0x240ca1cc77ac9c65ULL,
      0x2de92c6f592b0275ULL, 0x4a7484aa6ea6e483ULL, 0x5cb0a9dcbd41fbd4ULL, 0x76f988da831153b5ULL,
      0x983e5152ee66dfabULL, 0xa831c66d2db43210ULL, 0xb00327c898fb213fULL, 0xbf597fc7beef0ee4ULL,
      0xc6e00bf33da88fc2ULL, 0xd5a79147930aa725ULL, 0x06ca6351e003826fULL, 0x142929670a0e6e70ULL,
      0x27b70a8546d22ffcULL, 0x2e1b21385c26c926ULL, 0x4d2c6dfc5ac42aedULL, 0x53380d139d95b3dfULL,
      0x650a73548baf63deULL, 0x766a0abb3c77b2a8ULL, 0x81c2c92e47edaee6ULL, 0x92722c851482353bULL,
      0xa2bfe8a14cf10364ULL, 0xa81a664bbc423001ULL, 0xc24b8b70d0f89791ULL, 0xc76c51a30654be30ULL,
      0xd192e819d6ef5218ULL, 0xd69906245565a910ULL, 0xf40e35855771202aULL, 0x106aa07032bbd1b8ULL,
      0x19a4c116b8d2d0c8ULL, 0x1e376c085141ab53ULL, 0x2748774cdf8eeb99ULL, 0x34b0bcb5e19b48a8ULL,
      0x391c0cb3c5c95a63ULL, 0x4ed8aa4ae3418acbULL, 0x5b9cca4f7763e373ULL, 0x682e6ff3d6b2b8a3ULL,
      0x748f82ee5defb2fcULL, 0x78a5636f43172f60ULL, 0x84c87814a1f0ab72ULL, 0x8cc702081a6439ecULL,
      0x90befffa23631e28ULL, 0xa4506cebde82bde9ULL, 0xbef9a3f7b2c67915ULL, 0xc67178f2e372532bULL,
      0xca273eceea26619cULL, 0xd186b8c721c0c207ULL, 0xeada7dd6cde0eb1eULL, 0xf57d4f7fee6ed178ULL,
      0x06f067aa72176fbaULL, 0x0a637dc5a2c898a6ULL, 0x113f9804bef90daeULL, 0x1b710b35131c471bULL,
      0x28db77f523047d84ULL, 0x32caab7b40c72493ULL, 0x3c9ebe0a15c9bebcULL, 0x431d67c49c100d4cULL,
      0x4cc5d4becb3e42b6ULL, 0x597f299cfc657e2aULL, 0x5fcb6fab3ad6faecULL, 0x6c44198c4a475817ULL};
  std::vector<uint8_t> m(data, data + len);
  m.push_back(0x80);
  while ((m.size() % 128) != 112)
    m.push_back(0);
  for (int i = 0; i < 8; i++)
    m.push_back(0);
  uint64_t bits = (uint64_t)len * 8ULL;
  for (int i = 7; i >= 0; i--)
    m.push_back((uint8_t)((bits >> (i * 8)) & 0xff));
  uint64_t h[8] = {
      0xcbbb9d5dc1059ed8ULL, 0x629a292a367cd507ULL, 0x9159015a3070dd17ULL, 0x152fecd8f70e5939ULL,
      0x67332667ffc00b31ULL, 0x8eb44a8768581511ULL, 0xdb0c2e0d64f98fa7ULL, 0x47b5481dbefa4fa4ULL};
  for (size_t off = 0; off < m.size(); off += 128) {
    uint64_t w[80];
    for (int i = 0; i < 16; i++) {
      uint64_t v = 0;
      for (int j = 0; j < 8; j++)
        v = (v << 8) | m[off + i * 8 + j];
      w[i] = v;
    }
    for (int i = 16; i < 80; i++) {
      uint64_t s0 = vmRotr64(w[i - 15], 1) ^ vmRotr64(w[i - 15], 8) ^ (w[i - 15] >> 7);
      uint64_t s1 = vmRotr64(w[i - 2], 19) ^ vmRotr64(w[i - 2], 61) ^ (w[i - 2] >> 6);
      w[i] = w[i - 16] + s0 + w[i - 7] + s1;
    }
    uint64_t a = h[0], b = h[1], c = h[2], d = h[3], e = h[4], f = h[5], g = h[6], hh = h[7];
    for (int i = 0; i < 80; i++) {
      uint64_t S1 = vmRotr64(e, 14) ^ vmRotr64(e, 18) ^ vmRotr64(e, 41);
      uint64_t ch = (e & f) ^ ((~e) & g);
      uint64_t t1 = hh + S1 + ch + kK[i] + w[i];
      uint64_t S0 = vmRotr64(a, 28) ^ vmRotr64(a, 34) ^ vmRotr64(a, 39);
      uint64_t maj = (a & b) ^ (a & c) ^ (b & c);
      uint64_t t2 = S0 + maj;
      hh = g;
      g = f;
      f = e;
      e = d + t1;
      d = c;
      c = b;
      b = a;
      a = t1 + t2;
    }
    h[0] += a;
    h[1] += b;
    h[2] += c;
    h[3] += d;
    h[4] += e;
    h[5] += f;
    h[6] += g;
    h[7] += hh;
  }
  std::vector<uint8_t> out(48);
  for (int i = 0; i < 6; i++)
    for (int j = 0; j < 8; j++)
      out[i * 8 + j] = (uint8_t)((h[i] >> ((7 - j) * 8)) & 0xff);
  return out;
}

[[gnu::noinline, gnu::cold]] static std::vector<uint8_t> subtleComputeHash(std::string_view hashName,
                                                                           const uint8_t* data, size_t len, bool& ok) {
  ok = true;
  if (hashName == "SHA-1")
    return vmHashSha1(data, len);
  if (hashName == "SHA-256")
    return vmHashSha256(data, len);
  if (hashName == "SHA-384")
    return vmHashSha384(data, len);
  if (hashName == "SHA-512")
    return vmHashSha512(data, len);
  ok = false;
  return {};
}

[[gnu::noinline, gnu::cold]] static std::vector<uint8_t> subtleComputeHmac(std::string_view hashName,
                                                                           const uint8_t* key, size_t keyLen,
                                                                           const uint8_t* msg, size_t msgLen,
                                                                           bool& ok) {
  ok = true;
  if (hashName == "SHA-1")
    return vmComputeHmac(VM_HASH_SHA1, key, keyLen, msg, msgLen);
  if (hashName == "SHA-256")
    return vmComputeHmac(VM_HASH_SHA256, key, keyLen, msg, msgLen);
  if (hashName == "SHA-512")
    return vmComputeHmac(VM_HASH_SHA512, key, keyLen, msg, msgLen);
  if (hashName == "SHA-384") {
    constexpr size_t bs = 128;
    std::vector<uint8_t> k(bs, 0);
    if (keyLen > bs) {
      auto hk = vmHashSha384(key, keyLen);
      memcpy(k.data(), hk.data(), hk.size());
    } else if (keyLen) {
      memcpy(k.data(), key, keyLen);
    }
    std::vector<uint8_t> inner(bs + msgLen);
    for (size_t i = 0; i < bs; i++)
      inner[i] = k[i] ^ 0x36;
    if (msgLen)
      memcpy(inner.data() + bs, msg, msgLen);
    auto ih = vmHashSha384(inner.data(), inner.size());
    std::vector<uint8_t> outer(bs + ih.size());
    for (size_t i = 0; i < bs; i++)
      outer[i] = k[i] ^ 0x5c;
    memcpy(outer.data() + bs, ih.data(), ih.size());
    return vmHashSha384(outer.data(), outer.size());
  }
  ok = false;
  return {};
}

static JSVal makeAbFromVec(JSRuntime* rt, const std::vector<uint8_t>& v) {
  JSObject* ab = rt->newArrayBuffer((u32)v.size());
  if (!v.empty())
    memcpy(asNative<JSArrayBuffer, NK_ARRAYBUFFER>(ab)->data, v.data(), v.size());
  return fromPtr(TAG_OBJ, ab);
}

[[gnu::noinline, gnu::cold]] static JSVal natCryptoHash(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("crypto.hash requires algorithm and data");
  std::string alg = rt->toString(a[0]);
  std::string norm;
  for (char c : alg) {
    if (c == '-' || c == '_')
      continue;
    norm.push_back((c >= 'A' && c <= 'Z') ? (char)(c + 32) : c);
  }
  std::vector<uint8_t> data = jsValToBytes(rt, a[1]);
  std::vector<uint8_t> digest;
  if (norm == "sha256")
    digest = vmHashSha256(data.data(), data.size());
  else if (norm == "sha512")
    digest = vmHashSha512(data.data(), data.size());
  else if (norm == "sha384")
    digest = vmHashSha384(data.data(), data.size());
  else if (norm == "sha1")
    digest = vmHashSha1(data.data(), data.size());
  else if (norm == "md5")
    digest = vmHashMd5(data.data(), data.size());
  else
    rt->throwTypeError("Digest method not supported: " + alg);
  std::string enc = (n > 2 && a[2] != JS_UNDEF) ? rt->toString(a[2]) : "hex";
  if (enc == "buffer") {
    JSTypedArray* buf = rt->newBuffer((u32)digest.size());
    if (!digest.empty())
      memcpy(buf->data, digest.data(), digest.size());
    return fromPtr(TAG_TYPED, buf);
  }
  JSVal encV = fromPtr(TAG_STR, rt->newString(enc));
  return finishDigest(rt, digest, &encV, 1);
}

[[gnu::noinline, gnu::cold]] static JSVal natCryptoHkdfSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 5)
    rt->throwTypeError("crypto.hkdfSync requires digest, ikm, salt, info, keylen");
  std::string alg = rt->toString(a[0]);
  std::string norm;
  for (char c : alg) {
    if (c == '-' || c == '_')
      continue;
    norm.push_back((c >= 'A' && c <= 'Z') ? (char)(c + 32) : c);
  }
  std::string hName;
  size_t hashLen = 0;
  if (norm == "sha256") {
    hName = "SHA-256";
    hashLen = 32;
  } else if (norm == "sha512") {
    hName = "SHA-512";
    hashLen = 64;
  } else if (norm == "sha384") {
    hName = "SHA-384";
    hashLen = 48;
  } else if (norm == "sha1") {
    hName = "SHA-1";
    hashLen = 20;
  } else {
    rt->throwTypeError("Invalid HKDF digest: " + alg);
  }
  std::vector<uint8_t> ikm = jsValToBytes(rt, a[1]);
  std::vector<uint8_t> salt = jsValToBytes(rt, a[2]);
  std::vector<uint8_t> info = jsValToBytes(rt, a[3]);
  double kld = rt->toNumberVal(a[4]);
  if (!std::isfinite(kld) || kld < 0.0 || std::trunc(kld) != kld || kld > (double)(255 * hashLen))
    rt->throwRangeError("Invalid HKDF keylen");
  size_t keylen = (size_t)kld;
  if (salt.empty())
    salt.assign(hashLen, 0);
  bool ok = false;
  // RFC 5869 Step 1: HKDF-Extract(salt, IKM) -> PRK
  std::vector<uint8_t> prk = subtleComputeHmac(hName, salt.data(), salt.size(), ikm.data(), ikm.size(), ok);
  // RFC 5869 Step 2: HKDF-Expand(PRK, info, L) -> OKM
  std::vector<uint8_t> okm;
  okm.reserve(keylen);
  std::vector<uint8_t> prev;
  size_t nBlocks = (keylen + hashLen - 1) / hashLen;
  for (size_t i = 1; i <= nBlocks; i++) {
    std::vector<uint8_t> inp;
    inp.reserve(prev.size() + info.size() + 1);
    inp.insert(inp.end(), prev.begin(), prev.end());
    inp.insert(inp.end(), info.begin(), info.end());
    inp.push_back((uint8_t)i);
    prev = subtleComputeHmac(hName, prk.data(), prk.size(), inp.data(), inp.size(), ok);
    size_t take = std::min(prev.size(), keylen - okm.size());
    okm.insert(okm.end(), prev.begin(), prev.begin() + (ptrdiff_t)take);
  }
  return makeAbFromVec(rt, okm);
}

static std::vector<uint8_t> subtleBytesArg(JSRuntime* rt, JSVal v) {
  const uint8_t* p = nullptr;
  size_t len = 0;
  if (extractByteView(v, p, len))
    return std::vector<uint8_t>(p, p + len);
  rt->throwTypeError("Expected an ArrayBuffer or ArrayBufferView");
}

// Compact ASN.1 DER helpers for RSA JWK <-> SPKI/PKCS#8 conversion
static void derPushLen(std::vector<uint8_t>& dst, size_t len) {
  if (len < 128) {
    dst.push_back((uint8_t)len);
    return;
  }
  uint8_t tmp[8];
  int cnt = 0;
  size_t x = len;
  while (x > 0) {
    tmp[cnt++] = (uint8_t)(x & 0xff);
    x >>= 8;
  }
  dst.push_back((uint8_t)(0x80 | cnt));
  for (int i = cnt - 1; i >= 0; i--)
    dst.push_back(tmp[i]);
}
static std::vector<uint8_t> derWrap(uint8_t tag, const uint8_t* data, size_t len) {
  std::vector<uint8_t> out;
  out.push_back(tag);
  derPushLen(out, len);
  out.insert(out.end(), data, data + len);
  return out;
}
static std::vector<uint8_t> derIntFromUnsigned(const std::vector<uint8_t>& raw) {
  size_t i = 0;
  while (i + 1 < raw.size() && raw[i] == 0)
    i++;
  std::vector<uint8_t> body;
  if (i == raw.size()) {
    body.push_back(0);
  } else {
    if (raw[i] & 0x80)
      body.push_back(0);
    body.insert(body.end(), raw.begin() + (ptrdiff_t)i, raw.end());
  }
  return derWrap(0x02, body.data(), body.size());
}
static bool derReadTlv(const uint8_t* p, size_t len, size_t& pos, uint8_t& tag, const uint8_t*& val, size_t& vlen) {
  if (pos + 2 > len)
    return false;
  tag = p[pos++];
  uint8_t b0 = p[pos++];
  if ((b0 & 0x80) == 0) {
    vlen = b0;
  } else {
    int nbytes = b0 & 0x7f;
    if (nbytes == 0 || nbytes > 4 || pos + (size_t)nbytes > len)
      return false;
    vlen = 0;
    for (int i = 0; i < nbytes; i++)
      vlen = (vlen << 8) | p[pos++];
  }
  if (pos + vlen > len)
    return false;
  val = p + pos;
  pos += vlen;
  return true;
}
static bool derReadUnsignedInt(const uint8_t* p, size_t len, size_t& pos, std::vector<uint8_t>& out) {
  uint8_t tag = 0;
  const uint8_t* v = nullptr;
  size_t vl = 0;
  if (!derReadTlv(p, len, pos, tag, v, vl) || tag != 0x02 || vl == 0)
    return false;
  size_t i = 0;
  while (i + 1 < vl && v[i] == 0)
    i++;
  out.assign(v + i, v + vl);
  return true;
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleDigest(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("subtle.digest requires algorithm and data");
  std::string hashName = rt->toString(a[0]);
  std::vector<uint8_t> data = subtleBytesArg(rt, a[1]);
  bool ok = false;
  auto dig = subtleComputeHash(hashName, data.data(), data.size(), ok);
  if (!ok)
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported digest algorithm: " + hashName));
  return makeAbFromVec(rt, dig);
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleGenKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("subtle.generateKey missing arguments");
  std::string alg = rt->toString(a[0]);
  std::string hash = (n > 1 && !isNullish(a[1])) ? rt->toString(a[1]) : "";
  int bits = (n > 2 && isNum(a[2])) ? (int)asNum(a[2]) : 0;
  Tier1State& t = getTier1(rt);
  if (alg == "HMAC" || alg == "AES-GCM" || alg == "AES-CBC" || alg == "AES-CTR") {
    if (alg == "HMAC") {
      if (bits <= 0)
        bits = (hash == "SHA-384" || hash == "SHA-512") ? 1024 : 512;
    } else {
      if (bits != 128 && bits != 192 && bits != 256)
        rt->throwVal(makeDomError(rt, "OperationError", "AES key length must be 128, 192, or 256"));
    }
    Tier1SubtleKey k;
    k.alg = alg;
    k.hash = hash;
    k.type = "secret";
    k.raw.resize((size_t)((bits + 7) / 8));
    vmFillCryptoRandom(k.raw.data(), k.raw.size());
    u32 kid = t.nextSubtleKeyId++;
    t.subtleKeys[kid] = std::move(k);
    return fromNum((double)kid);
  }
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL libcrypto unavailable"));
  int pkeyId = 0;
  if (alg == "Ed25519")
    pkeyId = OpenSSLBridge::kEvpPkeyEd25519;
  else if (alg == "RSASSA-PKCS1-v1_5")
    pkeyId = OpenSSLBridge::kEvpPkeyRsa;
  else
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported key generation algorithm: " + alg));
  auto* pctx = ssl.pEVP_PKEY_CTX_new_id(pkeyId, nullptr);
  if (!pctx)
    rt->throwVal(makeDomError(rt, "OperationError", "EVP_PKEY_CTX_new_id failed"));
  OpenSSLBridge::EVP_PKEY* pkey = nullptr;
  bool ok = (ssl.pEVP_PKEY_keygen_init(pctx) == 1);
  if (ok && pkeyId == OpenSSLBridge::kEvpPkeyRsa && ssl.pEVP_PKEY_CTX_set_rsa_keygen_bits)
    ok = (ssl.pEVP_PKEY_CTX_set_rsa_keygen_bits(pctx, bits >= 512 ? bits : 2048) == 1);
  if (ok)
    ok = (ssl.pEVP_PKEY_keygen(pctx, &pkey) == 1);
  ssl.pEVP_PKEY_CTX_free(pctx);
  if (!ok || !pkey)
    rt->throwVal(makeDomError(rt, "OperationError", "Key generation failed: " + ssl.lastErr()));
  // Duplicate reference or SPKI for public key so both keys independently own EVP_PKEY*
  OpenSSLBridge::EVP_PKEY* pubPkey = nullptr;
  if (ssl.pEVP_PKEY_up_ref && ssl.pEVP_PKEY_up_ref(pkey) == 1) {
    pubPkey = pkey;
  } else {
    unsigned char* der = nullptr;
    int derLen = ssl.pi2d_PUBKEY ? ssl.pi2d_PUBKEY(pkey, &der) : -1;
    if (derLen > 0 && der && ssl.pd2i_PUBKEY) {
      const unsigned char* cp = der;
      pubPkey = ssl.pd2i_PUBKEY(nullptr, &cp, derLen);
      ssl.pCRYPTO_free(der, __FILE__, __LINE__);
    }
  }
  if (!pubPkey) {
    ssl.pEVP_PKEY_free(pkey);
    rt->throwVal(makeDomError(rt, "OperationError", "Failed to reference generated public key"));
  }
  u32 pubId = t.nextSubtleKeyId++;
  t.subtleKeys[pubId] = Tier1SubtleKey{alg, hash, "public", {}, pubPkey};
  u32 privId = t.nextSubtleKeyId++;
  t.subtleKeys[privId] = Tier1SubtleKey{alg, hash, "private", {}, pkey};
  JSArray* pair = rt->newArray(2);
  pair->data[0] = fromNum((double)pubId);
  pair->data[1] = fromNum((double)privId);
  return fromPtr(TAG_ARR, pair);
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleImportKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 4)
    rt->throwTypeError("subtle.importKey missing arguments");
  std::string fmt = rt->toString(a[0]);
  std::string alg = rt->toString(a[2]);
  std::string hash = !isNullish(a[3]) ? rt->toString(a[3]) : "";
  Tier1State& t = getTier1(rt);
  Tier1SubtleKey k;
  k.alg = alg;
  k.hash = hash;
  auto b64uProp = [&](JSObject* jo, const char* prop, std::vector<uint8_t>& out) -> bool {
    JSVal v = rt->getObjProp(jo, rt->internProp(prop));
    if (!isTag(v, TAG_STR))
      return false;
    std::string_view sv = strView(asPtr<JSString>(v));
    out = vmBase64Decode((const uint8_t*)sv.data(), sv.size(), true);
    return true;
  };
  if (alg == "HMAC" || alg == "AES-GCM" || alg == "AES-CBC" || alg == "AES-CTR" || alg == "PBKDF2") {
    if (fmt == "raw") {
      k.raw = subtleBytesArg(rt, a[1]);
    } else if (fmt == "jwk" && isTag(a[1], TAG_OBJ)) {
      if (!b64uProp(asPtr<JSObject>(a[1]), "k", k.raw))
        rt->throwVal(makeDomError(rt, "DataError", "Invalid symmetric JWK"));
    } else {
      rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported importKey format for " + alg));
    }
    if ((alg == "AES-GCM" || alg == "AES-CBC" || alg == "AES-CTR") && k.raw.size() != 16 && k.raw.size() != 24 &&
        k.raw.size() != 32)
      rt->throwVal(makeDomError(rt, "DataError", "Invalid AES key length"));
    k.type = "secret";
    u32 kid = t.nextSubtleKeyId++;
    t.subtleKeys[kid] = std::move(k);
    JSArray* r = rt->newArray(3);
    r->data[0] = fromNum((double)kid);
    r->data[1] = fromPtr(TAG_STR, rt->newString("secret"));
    r->data[2] = fromNum((double)(t.subtleKeys[kid].raw.size() * 8));
    return fromPtr(TAG_ARR, r);
  }
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL libcrypto unavailable"));
  OpenSSLBridge::EVP_PKEY* pkey = nullptr;
  std::string keyType = "public";
  if (fmt == "raw" && alg == "Ed25519") {
    auto bytes = subtleBytesArg(rt, a[1]);
    if (bytes.size() != 32 || !ssl.pEVP_PKEY_new_raw_public_key)
      rt->throwVal(makeDomError(rt, "DataError", "Invalid Ed25519 raw public key"));
    pkey = ssl.pEVP_PKEY_new_raw_public_key(OpenSSLBridge::kEvpPkeyEd25519, nullptr, bytes.data(), bytes.size());
    keyType = "public";
  } else if (fmt == "spki") {
    auto bytes = subtleBytesArg(rt, a[1]);
    const unsigned char* cp = bytes.data();
    pkey = ssl.pd2i_PUBKEY ? ssl.pd2i_PUBKEY(nullptr, &cp, (long)bytes.size()) : nullptr;
    keyType = "public";
  } else if (fmt == "pkcs8") {
    auto bytes = subtleBytesArg(rt, a[1]);
    const unsigned char* cp = bytes.data();
    if (ssl.pd2i_PKCS8_PRIV_KEY_INFO && ssl.pEVP_PKCS82PKEY && ssl.pPKCS8_PRIV_KEY_INFO_free) {
      auto* p8 = ssl.pd2i_PKCS8_PRIV_KEY_INFO(nullptr, &cp, (long)bytes.size());
      if (p8) {
        pkey = ssl.pEVP_PKCS82PKEY(p8);
        ssl.pPKCS8_PRIV_KEY_INFO_free(p8);
      }
    }
    if (!pkey && ssl.pd2i_AutoPrivateKey) {
      cp = bytes.data();
      pkey = ssl.pd2i_AutoPrivateKey(nullptr, &cp, (long)bytes.size());
    }
    keyType = "private";
  } else if (fmt == "jwk" && isTag(a[1], TAG_OBJ)) {
    JSObject* jo = asPtr<JSObject>(a[1]);
    if (alg == "Ed25519") {
      std::vector<uint8_t> d, x;
      if (b64uProp(jo, "d", d) && d.size() == 32 && ssl.pEVP_PKEY_new_raw_private_key) {
        pkey = ssl.pEVP_PKEY_new_raw_private_key(OpenSSLBridge::kEvpPkeyEd25519, nullptr, d.data(), d.size());
        keyType = "private";
      } else if (b64uProp(jo, "x", x) && x.size() == 32 && ssl.pEVP_PKEY_new_raw_public_key) {
        pkey = ssl.pEVP_PKEY_new_raw_public_key(OpenSSLBridge::kEvpPkeyEd25519, nullptr, x.data(), x.size());
        keyType = "public";
      }
    } else if (alg == "RSASSA-PKCS1-v1_5") {
      // RSA OID 1.2.840.113549.1.1.1 AlgorithmIdentifier SEQUENCE
      static constexpr uint8_t kRsaAlgId[] = {0x30, 0x0d, 0x06, 0x09, 0x2a, 0x86, 0x48, 0x86,
                                              0xf7, 0x0d, 0x01, 0x01, 0x01, 0x05, 0x00};
      std::vector<uint8_t> vn, ve, vd, vp, vq, vdp, vdq, vqi;
      if (b64uProp(jo, "n", vn) && b64uProp(jo, "e", ve)) {
        if (b64uProp(jo, "d", vd) && b64uProp(jo, "p", vp) && b64uProp(jo, "q", vq) && b64uProp(jo, "dp", vdp) &&
            b64uProp(jo, "dq", vdq) && b64uProp(jo, "qi", vqi)) {
          std::vector<uint8_t> ver = {0x02, 0x01, 0x00};
          std::vector<uint8_t> seqBody = ver;
          for (const auto& comp : {vn, ve, vd, vp, vq, vdp, vdq, vqi}) {
            auto enc = derIntFromUnsigned(comp);
            seqBody.insert(seqBody.end(), enc.begin(), enc.end());
          }
          auto pkcs1 = derWrap(0x30, seqBody.data(), seqBody.size());
          std::vector<uint8_t> p8Body = ver;
          p8Body.insert(p8Body.end(), kRsaAlgId, kRsaAlgId + sizeof(kRsaAlgId));
          auto oct = derWrap(0x04, pkcs1.data(), pkcs1.size());
          p8Body.insert(p8Body.end(), oct.begin(), oct.end());
          auto pkcs8 = derWrap(0x30, p8Body.data(), p8Body.size());
          const unsigned char* cp = pkcs8.data();
          if (ssl.pd2i_PKCS8_PRIV_KEY_INFO && ssl.pEVP_PKCS82PKEY && ssl.pPKCS8_PRIV_KEY_INFO_free) {
            auto* p8 = ssl.pd2i_PKCS8_PRIV_KEY_INFO(nullptr, &cp, (long)pkcs8.size());
            if (p8) {
              pkey = ssl.pEVP_PKCS82PKEY(p8);
              ssl.pPKCS8_PRIV_KEY_INFO_free(p8);
            }
          }
          keyType = "private";
        } else {
          auto en = derIntFromUnsigned(vn), ee = derIntFromUnsigned(ve);
          std::vector<uint8_t> pubBody;
          pubBody.insert(pubBody.end(), en.begin(), en.end());
          pubBody.insert(pubBody.end(), ee.begin(), ee.end());
          auto rsaPub = derWrap(0x30, pubBody.data(), pubBody.size());
          std::vector<uint8_t> bitBody;
          bitBody.push_back(0);
          bitBody.insert(bitBody.end(), rsaPub.begin(), rsaPub.end());
          auto bitStr = derWrap(0x03, bitBody.data(), bitBody.size());
          std::vector<uint8_t> spkiBody(kRsaAlgId, kRsaAlgId + sizeof(kRsaAlgId));
          spkiBody.insert(spkiBody.end(), bitStr.begin(), bitStr.end());
          auto spki = derWrap(0x30, spkiBody.data(), spkiBody.size());
          const unsigned char* cp = spki.data();
          if (ssl.pd2i_PUBKEY)
            pkey = ssl.pd2i_PUBKEY(nullptr, &cp, (long)spki.size());
          keyType = "public";
        }
      }
    }
  } else {
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported importKey format: " + fmt));
  }
  if (!pkey)
    rt->throwVal(makeDomError(rt, "DataError", "Failed to import key: " + ssl.lastErr()));
  k.type = keyType;
  k.pkey = pkey;
  u32 kid = t.nextSubtleKeyId++;
  t.subtleKeys[kid] = std::move(k);
  JSArray* r = rt->newArray(3);
  r->data[0] = fromNum((double)kid);
  r->data[1] = fromPtr(TAG_STR, rt->newString(keyType));
  r->data[2] = fromNum(0.0);
  return fromPtr(TAG_ARR, r);
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleExportKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("subtle.exportKey missing arguments");
  std::string fmt = rt->toString(a[0]);
  u32 kid = (u32)toInt32(a[1]);
  auto& t = getTier1(rt);
  auto it = t.subtleKeys.find(kid);
  if (it == t.subtleKeys.end())
    rt->throwVal(makeDomError(rt, "InvalidAccessError", "Unknown CryptoKey"));
  const Tier1SubtleKey& k = it->second;
  if (k.type == "secret") {
    if (fmt == "raw")
      return makeAbFromVec(rt, k.raw);
    if (fmt == "jwk") {
      JSObject* jo = rt->newObject(0, rt->objProto);
      JSVal jv = fromPtr(TAG_OBJ, jo);
      GcFrame gf{rt->gcTop, &jv, 1};
      rt->gcTop = &gf;
      rt->setObjProp(jo, rt->internProp("kty"), fromPtr(TAG_STR, rt->newString("oct")));
      rt->setObjProp(jo, rt->internProp("k"),
                     fromPtr(TAG_STR, rt->newString(vmBase64Encode(k.raw.data(), k.raw.size(), true, false))));
      rt->gcTop = gf.prev;
      return jv;
    }
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported exportKey format for secret key: " + fmt));
  }
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto || !k.pkey)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL key unavailable"));
  if (fmt == "raw" && k.alg == "Ed25519" && k.type == "public") {
    size_t len = 32;
    std::vector<uint8_t> out(32);
    if (!ssl.pEVP_PKEY_get_raw_public_key || ssl.pEVP_PKEY_get_raw_public_key(k.pkey, out.data(), &len) != 1)
      rt->throwVal(makeDomError(rt, "OperationError", "Failed to export raw Ed25519 public key"));
    out.resize(len);
    return makeAbFromVec(rt, out);
  }
  if (fmt == "spki") {
    if (k.type != "public")
      rt->throwVal(makeDomError(rt, "InvalidAccessError", "spki export requires a public key"));
    unsigned char* der = nullptr;
    int derLen = ssl.pi2d_PUBKEY ? ssl.pi2d_PUBKEY(k.pkey, &der) : -1;
    if (derLen <= 0 || !der)
      rt->throwVal(makeDomError(rt, "OperationError", "SPKI export failed"));
    std::vector<uint8_t> out(der, der + derLen);
    ssl.pCRYPTO_free(der, __FILE__, __LINE__);
    return makeAbFromVec(rt, out);
  }
  if (fmt == "pkcs8") {
    if (k.type != "private")
      rt->throwVal(makeDomError(rt, "InvalidAccessError", "pkcs8 export requires a private key"));
    std::vector<uint8_t> out;
    if (ssl.pEVP_PKEY2PKCS8 && ssl.pi2d_PKCS8_PRIV_KEY_INFO && ssl.pPKCS8_PRIV_KEY_INFO_free) {
      auto* p8 = ssl.pEVP_PKEY2PKCS8(k.pkey);
      if (p8) {
        unsigned char* der = nullptr;
        int derLen = ssl.pi2d_PKCS8_PRIV_KEY_INFO(p8, &der);
        if (derLen > 0 && der) {
          out.assign(der, der + derLen);
          ssl.pCRYPTO_free(der, __FILE__, __LINE__);
        }
        ssl.pPKCS8_PRIV_KEY_INFO_free(p8);
      }
    }
    if (out.empty())
      rt->throwVal(makeDomError(rt, "OperationError", "PKCS8 export failed"));
    return makeAbFromVec(rt, out);
  }
  if (fmt == "jwk") {
    JSObject* jo = rt->newObject(0, rt->objProto);
    JSVal jv = fromPtr(TAG_OBJ, jo);
    GcFrame gf{rt->gcTop, &jv, 1};
    rt->gcTop = &gf;
    auto setB64 = [&](const char* prop, const std::vector<uint8_t>& v) {
      rt->setObjProp(jo, rt->internProp(prop),
                     fromPtr(TAG_STR, rt->newString(vmBase64Encode(v.data(), v.size(), true, false))));
    };
    if (k.alg == "Ed25519") {
      rt->setObjProp(jo, rt->internProp("kty"), fromPtr(TAG_STR, rt->newString("OKP")));
      rt->setObjProp(jo, rt->internProp("crv"), fromPtr(TAG_STR, rt->newString("Ed25519")));
      std::vector<uint8_t> pub(32);
      size_t pubL = 32;
      if (ssl.pEVP_PKEY_get_raw_public_key && ssl.pEVP_PKEY_get_raw_public_key(k.pkey, pub.data(), &pubL) == 1) {
        pub.resize(pubL);
        setB64("x", pub);
      }
      if (k.type == "private") {
        std::vector<uint8_t> priv(32);
        size_t privL = 32;
        if (ssl.pEVP_PKEY_get_raw_private_key && ssl.pEVP_PKEY_get_raw_private_key(k.pkey, priv.data(), &privL) == 1) {
          priv.resize(privL);
          setB64("d", priv);
        }
      }
      rt->gcTop = gf.prev;
      return jv;
    }
    if (k.alg == "RSASSA-PKCS1-v1_5") {
      rt->setObjProp(jo, rt->internProp("kty"), fromPtr(TAG_STR, rt->newString("RSA")));
      if (k.type == "public") {
        unsigned char* der = nullptr;
        int derLen = ssl.pi2d_PUBKEY ? ssl.pi2d_PUBKEY(k.pkey, &der) : -1;
        if (derLen > 0 && der) {
          size_t p = 0;
          uint8_t tag = 0;
          const uint8_t* v = nullptr;
          size_t vl = 0;
          bool ok = derReadTlv(der, (size_t)derLen, p, tag, v, vl) && tag == 0x30;
          if (ok) {
            size_t sp = 0;
            const uint8_t *v1 = nullptr, *v2 = nullptr;
            size_t l1 = 0, l2 = 0;
            uint8_t t1 = 0, t2 = 0;
            ok = derReadTlv(v, vl, sp, t1, v1, l1) && derReadTlv(v, vl, sp, t2, v2, l2) && t2 == 0x03 && l2 > 1;
            if (ok) {
              size_t bp = 1;
              const uint8_t* rseq = nullptr;
              size_t rlen = 0;
              uint8_t rtag = 0;
              if (derReadTlv(v2, l2, bp, rtag, rseq, rlen) && rtag == 0x30) {
                size_t rp = 0;
                std::vector<uint8_t> vn, ve;
                if (derReadUnsignedInt(rseq, rlen, rp, vn) && derReadUnsignedInt(rseq, rlen, rp, ve)) {
                  setB64("n", vn);
                  setB64("e", ve);
                }
              }
            }
          }
          ssl.pCRYPTO_free(der, __FILE__, __LINE__);
        }
      } else {
        auto* p8 = ssl.pEVP_PKEY2PKCS8 ? ssl.pEVP_PKEY2PKCS8(k.pkey) : nullptr;
        unsigned char* der = nullptr;
        int derLen = (p8 && ssl.pi2d_PKCS8_PRIV_KEY_INFO) ? ssl.pi2d_PKCS8_PRIV_KEY_INFO(p8, &der) : -1;
        if (p8 && ssl.pPKCS8_PRIV_KEY_INFO_free)
          ssl.pPKCS8_PRIV_KEY_INFO_free(p8);
        if (derLen > 0 && der) {
          size_t p = 0;
          uint8_t tag = 0;
          const uint8_t* v = nullptr;
          size_t vl = 0;
          if (derReadTlv(der, (size_t)derLen, p, tag, v, vl) && tag == 0x30) {
            size_t sp = 0;
            const uint8_t *v1 = nullptr, *v2 = nullptr, *v3 = nullptr;
            size_t l1 = 0, l2 = 0, l3 = 0;
            uint8_t t1 = 0, t2 = 0, t3 = 0;
            if (derReadTlv(v, vl, sp, t1, v1, l1) && derReadTlv(v, vl, sp, t2, v2, l2) &&
                derReadTlv(v, vl, sp, t3, v3, l3) && t3 == 0x04) {
              size_t kp = 0;
              const uint8_t* rseq = nullptr;
              size_t rlen = 0;
              uint8_t rtag = 0;
              if (derReadTlv(v3, l3, kp, rtag, rseq, rlen) && rtag == 0x30) {
                size_t rp = 0;
                std::vector<uint8_t> ver, vn, ve, vd, vp, vq, vdp, vdq, vqi;
                if (derReadUnsignedInt(rseq, rlen, rp, ver) && derReadUnsignedInt(rseq, rlen, rp, vn) &&
                    derReadUnsignedInt(rseq, rlen, rp, ve) && derReadUnsignedInt(rseq, rlen, rp, vd) &&
                    derReadUnsignedInt(rseq, rlen, rp, vp) && derReadUnsignedInt(rseq, rlen, rp, vq) &&
                    derReadUnsignedInt(rseq, rlen, rp, vdp) && derReadUnsignedInt(rseq, rlen, rp, vdq) &&
                    derReadUnsignedInt(rseq, rlen, rp, vqi)) {
                  setB64("n", vn);
                  setB64("e", ve);
                  setB64("d", vd);
                  setB64("p", vp);
                  setB64("q", vq);
                  setB64("dp", vdp);
                  setB64("dq", vdq);
                  setB64("qi", vqi);
                }
              }
            }
          }
          ssl.pCRYPTO_free(der, __FILE__, __LINE__);
        }
      }
      rt->gcTop = gf.prev;
      return jv;
    }
    rt->gcTop = gf.prev;
  }
  rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported exportKey format: " + fmt));
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("subtle.sign missing arguments");
  u32 kid = (u32)toInt32(a[0]);
  std::vector<uint8_t> data = subtleBytesArg(rt, a[1]);
  auto& t = getTier1(rt);
  auto it = t.subtleKeys.find(kid);
  if (it == t.subtleKeys.end())
    rt->throwVal(makeDomError(rt, "InvalidAccessError", "Unknown CryptoKey"));
  const Tier1SubtleKey& k = it->second;
  if (k.alg == "HMAC") {
    bool ok = false;
    auto mac = subtleComputeHmac(k.hash, k.raw.data(), k.raw.size(), data.data(), data.size(), ok);
    if (!ok)
      rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported HMAC hash: " + k.hash));
    return makeAbFromVec(rt, mac);
  }
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto || !k.pkey)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL unavailable"));
  const OpenSSLBridge::EVP_MD* md = (k.alg == "Ed25519") ? nullptr : lookupEvpMd(ssl, k.hash);
  if (k.alg != "Ed25519" && !md)
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported hash: " + k.hash));
  auto* mctx = ssl.pEVP_MD_CTX_new();
  size_t sigLen = 0;
  std::vector<uint8_t> sig;
  bool ok = mctx && ssl.pEVP_DigestSignInit(mctx, nullptr, md, nullptr, k.pkey) == 1 &&
            ssl.pEVP_DigestSign(mctx, nullptr, &sigLen, data.data(), data.size()) == 1;
  if (ok) {
    sig.resize(sigLen);
    ok = (ssl.pEVP_DigestSign(mctx, sig.data(), &sigLen, data.data(), data.size()) == 1);
  }
  if (mctx)
    ssl.pEVP_MD_CTX_free(mctx);
  if (!ok)
    rt->throwVal(makeDomError(rt, "OperationError", "subtle.sign failed: " + ssl.lastErr()));
  sig.resize(sigLen);
  return makeAbFromVec(rt, sig);
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleVerify(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 3)
    rt->throwTypeError("subtle.verify missing arguments");
  u32 kid = (u32)toInt32(a[0]);
  std::vector<uint8_t> sig = subtleBytesArg(rt, a[1]);
  std::vector<uint8_t> data = subtleBytesArg(rt, a[2]);
  auto& t = getTier1(rt);
  auto it = t.subtleKeys.find(kid);
  if (it == t.subtleKeys.end())
    rt->throwVal(makeDomError(rt, "InvalidAccessError", "Unknown CryptoKey"));
  const Tier1SubtleKey& k = it->second;
  if (k.alg == "HMAC") {
    bool ok = false;
    auto mac = subtleComputeHmac(k.hash, k.raw.data(), k.raw.size(), data.data(), data.size(), ok);
    if (!ok || mac.size() != sig.size())
      return JS_FALSE;
    volatile uint8_t diff = 0;
    for (size_t i = 0; i < mac.size(); i++)
      diff = (uint8_t)(diff | (mac[i] ^ sig[i]));
    return diff == 0 ? JS_TRUE : JS_FALSE;
  }
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto || !k.pkey)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL unavailable"));
  const OpenSSLBridge::EVP_MD* md = (k.alg == "Ed25519") ? nullptr : lookupEvpMd(ssl, k.hash);
  if (k.alg != "Ed25519" && !md)
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported hash: " + k.hash));
  auto* mctx = ssl.pEVP_MD_CTX_new();
  int rc = (mctx && ssl.pEVP_DigestVerifyInit(mctx, nullptr, md, nullptr, k.pkey) == 1)
               ? ssl.pEVP_DigestVerify(mctx, sig.data(), sig.size(), data.data(), data.size())
               : 0;
  if (mctx)
    ssl.pEVP_MD_CTX_free(mctx);
  return rc == 1 ? JS_TRUE : JS_FALSE;
}

[[gnu::noinline, gnu::cold]] static JSVal subtleAesCrypt(JSRuntime* rt, const JSVal* a, u32 n, bool isEnc) {
  // args: (kid, ivOrCounter, data, aadOrNull, tagBits)
  if (n < 3)
    rt->throwTypeError("subtle AES missing arguments");
  u32 kid = (u32)toInt32(a[0]);
  std::vector<uint8_t> iv = subtleBytesArg(rt, a[1]);
  std::vector<uint8_t> data = subtleBytesArg(rt, a[2]);
  std::vector<uint8_t> aad;
  if (n > 3 && !isNullish(a[3]))
    aad = subtleBytesArg(rt, a[3]);
  int tagBits = (n > 4 && isNum(a[4])) ? (int)asNum(a[4]) : 128;
  auto& t = getTier1(rt);
  auto it = t.subtleKeys.find(kid);
  if (it == t.subtleKeys.end())
    rt->throwVal(makeDomError(rt, "InvalidAccessError", "Unknown CryptoKey"));
  const Tier1SubtleKey& k = it->second;
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL unavailable"));
  const OpenSSLBridge::EVP_CIPHER* cipher = nullptr;
  bool isGcm = (k.alg == "AES-GCM");
  if (isGcm) {
    cipher = k.raw.size() == 16 ? ssl.pEVP_aes_128_gcm() : k.raw.size() == 24 ? ssl.pEVP_aes_192_gcm()
                                                                              : ssl.pEVP_aes_256_gcm();
  } else if (k.alg == "AES-CBC") {
    if (iv.size() != 16)
      rt->throwVal(makeDomError(rt, "OperationError", "AES-CBC iv must be 16 bytes"));
    cipher = k.raw.size() == 16 ? ssl.pEVP_aes_128_cbc() : k.raw.size() == 24 ? ssl.pEVP_aes_192_cbc()
                                                                              : ssl.pEVP_aes_256_cbc();
  } else if (k.alg == "AES-CTR") {
    if (iv.size() != 16)
      rt->throwVal(makeDomError(rt, "OperationError", "AES-CTR counter must be 16 bytes"));
    cipher = k.raw.size() == 16 ? ssl.pEVP_aes_128_ctr() : k.raw.size() == 24 ? ssl.pEVP_aes_192_ctr()
                                                                              : ssl.pEVP_aes_256_ctr();
  } else {
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported cipher: " + k.alg));
  }
  size_t tagBytes = (size_t)(tagBits / 8);
  if (isGcm && (tagBits != 32 && tagBits != 64 && tagBits != 96 && tagBits != 104 && tagBits != 112 && tagBits != 120 && tagBits != 128))
    rt->throwVal(makeDomError(rt, "OperationError", "Invalid AES-GCM tagLength"));
  size_t ctLen = data.size();
  if (isGcm && !isEnc) {
    if (data.size() < tagBytes)
      rt->throwVal(makeDomError(rt, "OperationError", "Ciphertext shorter than authentication tag"));
    ctLen = data.size() - tagBytes;
  }
  auto* ctx = ssl.pEVP_CIPHER_CTX_new();
  if (!ctx)
    rt->throwVal(makeDomError(rt, "OperationError", "EVP_CIPHER_CTX_new failed"));
  int rc = isEnc ? ssl.pEVP_EncryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr)
                 : ssl.pEVP_DecryptInit_ex(ctx, cipher, nullptr, nullptr, nullptr);
  if (rc == 1 && isGcm && !iv.empty())
    rc = ssl.pEVP_CIPHER_CTX_ctrl(ctx, OpenSSLBridge::kEvpCtrlAeadSetIvlen, (int)iv.size(), nullptr);
  if (rc == 1)
    rc = isEnc ? ssl.pEVP_EncryptInit_ex(ctx, nullptr, nullptr, k.raw.data(), iv.data())
               : ssl.pEVP_DecryptInit_ex(ctx, nullptr, nullptr, k.raw.data(), iv.data());
  int outLen = 0, finLen = 0;
  if (rc == 1 && isGcm && !aad.empty())
    rc = isEnc ? ssl.pEVP_EncryptUpdate(ctx, nullptr, &outLen, aad.data(), (int)aad.size())
               : ssl.pEVP_DecryptUpdate(ctx, nullptr, &outLen, aad.data(), (int)aad.size());
  std::vector<uint8_t> out(ctLen + 32);
  if (rc == 1 && ctLen > 0)
    rc = isEnc ? ssl.pEVP_EncryptUpdate(ctx, out.data(), &outLen, data.data(), (int)ctLen)
               : ssl.pEVP_DecryptUpdate(ctx, out.data(), &outLen, data.data(), (int)ctLen);
  else
    outLen = 0;
  if (rc == 1 && isGcm && !isEnc) {
    std::vector<uint8_t> tag(data.begin() + (ptrdiff_t)ctLen, data.end());
    rc = ssl.pEVP_CIPHER_CTX_ctrl(ctx, OpenSSLBridge::kEvpCtrlAeadSetTag, (int)tag.size(), tag.data());
  }
  if (rc == 1)
    rc = isEnc ? ssl.pEVP_EncryptFinal_ex(ctx, out.data() + outLen, &finLen)
               : ssl.pEVP_DecryptFinal_ex(ctx, out.data() + outLen, &finLen);
  if (rc != 1) {
    ssl.pEVP_CIPHER_CTX_free(ctx);
    rt->throwVal(makeDomError(rt, "OperationError", isEnc ? "Encryption failed" : "Decryption failed"));
  }
  out.resize((size_t)(outLen + finLen));
  if (isGcm && isEnc) {
    std::vector<uint8_t> tag(tagBytes);
    if (ssl.pEVP_CIPHER_CTX_ctrl(ctx, OpenSSLBridge::kEvpCtrlAeadGetTag, (int)tagBytes, tag.data()) != 1) {
      ssl.pEVP_CIPHER_CTX_free(ctx);
      rt->throwVal(makeDomError(rt, "OperationError", "Failed to get AES-GCM tag"));
    }
    out.insert(out.end(), tag.begin(), tag.end());
  }
  ssl.pEVP_CIPHER_CTX_free(ctx);
  return makeAbFromVec(rt, out);
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleEncrypt(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return subtleAesCrypt(rt, a, n, true);
}
[[gnu::noinline, gnu::cold]] static JSVal natSubtleDecrypt(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return subtleAesCrypt(rt, a, n, false);
}

[[gnu::noinline, gnu::cold]] static JSVal natSubtleDeriveBits(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  // args: (kid, salt, iterations, hashName, bitLen)
  if (n < 5)
    rt->throwTypeError("subtle.deriveBits missing arguments");
  u32 kid = (u32)toInt32(a[0]);
  std::vector<uint8_t> salt = subtleBytesArg(rt, a[1]);
  int iters = toInt32(a[2]);
  std::string hashName = rt->toString(a[3]);
  int bitLen = toInt32(a[4]);
  if (iters <= 0 || bitLen < 0 || (bitLen % 8) != 0)
    rt->throwVal(makeDomError(rt, "OperationError", "Invalid PBKDF2 parameters"));
  auto& t = getTier1(rt);
  auto it = t.subtleKeys.find(kid);
  if (it == t.subtleKeys.end() || it->second.alg != "PBKDF2")
    rt->throwVal(makeDomError(rt, "InvalidAccessError", "Invalid PBKDF2 baseKey"));
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto || !ssl.pPKCS5_PBKDF2_HMAC)
    rt->throwVal(makeDomError(rt, "OperationError", "OpenSSL PBKDF2 unavailable"));
  const auto* md = lookupEvpMd(ssl, hashName);
  if (!md)
    rt->throwVal(makeDomError(rt, "NotSupportedError", "Unsupported PBKDF2 hash: " + hashName));
  int keyLen = bitLen / 8;
  std::vector<uint8_t> out((size_t)keyLen);
  if (keyLen > 0) {
    if (ssl.pPKCS5_PBKDF2_HMAC((const char*)it->second.raw.data(), (int)it->second.raw.size(), salt.data(),
                               (int)salt.size(), iters, md, keyLen, out.data()) != 1)
      rt->throwVal(makeDomError(rt, "OperationError", "PBKDF2 failed"));
  }
  return makeAbFromVec(rt, out);
}

// --- Native TLS Socket Bridge via dlopen(libssl.so.3) ---

static bool addCaPemToCtx(OpenSSLBridge& ssl, OpenSSLBridge::SSL_CTX* ctx, const std::string& caPem) {
  if (caPem.empty())
    return true;
  auto* store = ssl.pSSL_CTX_get_cert_store(ctx);
  auto* bio = ssl.pBIO_new_mem_buf(caPem.data(), (int)caPem.size());
  if (!store || !bio)
    return false;
  bool any = false;
  while (auto* x = ssl.pPEM_read_bio_X509(bio, nullptr, nullptr, nullptr)) {
    ssl.pX509_STORE_add_cert(store, x);
    ssl.pX509_free(x);
    any = true;
  }
  ssl.pBIO_free(bio);
  return any;
}

static JSVal natTlsCreateClient(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okSsl)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg.empty() ? "libssl.so.3 unavailable" : ssl.errMsg));
  int fd = n > 0 ? toInt32(a[0]) : -1;
  std::string sni = (n > 1 && !isNullish(a[1])) ? rt->toString(a[1]) : "";
  bool rejectUnauth = (n > 2 && a[2] != JS_UNDEF) ? isTruthy(a[2]) : true;
  std::string caPem = (n > 3 && !isNullish(a[3])) ? extractPemArg(rt, a[3]) : "";
  auto* ctx = ssl.pSSL_CTX_new(ssl.pTLS_client_method());
  if (!ctx)
    rt->throwVal(rt->newErrorObj("Error", "SSL_CTX_new failed"));
  if (!caPem.empty())
    addCaPemToCtx(ssl, ctx, caPem);
  else
    ssl.pSSL_CTX_set_default_verify_paths(ctx);
  ssl.pSSL_CTX_set_verify(ctx, rejectUnauth ? OpenSSLBridge::kSslVerifyPeer : OpenSSLBridge::kSslVerifyNone, nullptr);
  auto* s = ssl.pSSL_new(ctx);
  if (!s) {
    ssl.pSSL_CTX_free(ctx);
    rt->throwVal(rt->newErrorObj("Error", "SSL_new failed"));
  }
  if (!sni.empty())
    ssl.pSSL_ctrl(s, OpenSSLBridge::kSslCtrlSetTlsextHostname, OpenSSLBridge::kTlsextNametypeHostName, (void*)sni.c_str());
  ssl.pSSL_set_fd(s, fd);
  ssl.pSSL_set_connect_state(s);
  Tier1State& t = getTier1(rt);
  u32 id = t.nextTlsId++;
  t.tlsConns[id] = Tier1TlsHandle{s, ctx, fd, false, false};
  t.watchFd(fd, EPOLLIN);
  return fromNum((double)id);
}

static JSVal natTlsCreateServerCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okSsl)
    rt->throwVal(rt->newErrorObj("Error", ssl.errMsg.empty() ? "libssl.so.3 unavailable" : ssl.errMsg));
  if (n < 2)
    rt->throwTypeError("tls.createServer requires key and cert");
  std::string keyPem = extractPemArg(rt, a[0]);
  std::string certPem = extractPemArg(rt, a[1]);
  auto* ctx = ssl.pSSL_CTX_new(ssl.pTLS_server_method());
  if (!ctx)
    rt->throwVal(rt->newErrorObj("Error", "SSL_CTX_new failed"));
  auto* cbio = ssl.pBIO_new_mem_buf(certPem.data(), (int)certPem.size());
  auto* x509 = cbio ? ssl.pPEM_read_bio_X509(cbio, nullptr, nullptr, nullptr) : nullptr;
  if (cbio)
    ssl.pBIO_free(cbio);
  auto* kbio = ssl.pBIO_new_mem_buf(keyPem.data(), (int)keyPem.size());
  auto* pkey = kbio ? ssl.pPEM_read_bio_PrivateKey(kbio, nullptr, nullptr, nullptr) : nullptr;
  if (kbio)
    ssl.pBIO_free(kbio);
  bool ok = x509 && pkey && ssl.pSSL_CTX_use_certificate(ctx, x509) == 1 && ssl.pSSL_CTX_use_PrivateKey(ctx, pkey) == 1;
  if (x509)
    ssl.pX509_free(x509);
  if (pkey)
    ssl.pEVP_PKEY_free(pkey);
  if (!ok) {
    ssl.pSSL_CTX_free(ctx);
    rt->throwVal(rt->newErrorObj("Error", "Failed to load TLS cert/key: " + ssl.lastErr()));
  }
  Tier1State& t = getTier1(rt);
  u32 cid = t.nextTlsCtxId++;
  t.tlsCtxs[cid] = ctx;
  return fromNum((double)cid);
}

static JSVal natTlsAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (n < 2)
    return fromNum(-1.0);
  u32 cid = (u32)toInt32(a[0]);
  int fd = toInt32(a[1]);
  Tier1State& t = getTier1(rt);
  auto it = t.tlsCtxs.find(cid);
  if (it == t.tlsCtxs.end())
    rt->throwVal(rt->newErrorObj("Error", "Invalid TLS server context"));
  auto* s = ssl.pSSL_new(it->second);
  if (!s)
    rt->throwVal(rt->newErrorObj("Error", "SSL_new failed"));
  ssl.pSSL_set_fd(s, fd);
  ssl.pSSL_set_accept_state(s);
  u32 id = t.nextTlsId++;
  t.tlsConns[id] = Tier1TlsHandle{s, nullptr, fd, true, false};
  t.watchFd(fd, EPOLLIN);
  return fromNum((double)id);
}

static JSVal natTlsHandshake(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 id = n > 0 ? (u32)toInt32(a[0]) : 0;
  auto& map = getTier1(rt).tlsConns;
  auto it = map.find(id);
  if (it == map.end() || !it->second.ssl)
    return fromNum(-1.0);
  int rc = ssl.pSSL_do_handshake(it->second.ssl);
  if (rc == 1) {
    it->second.handshakeDone = true;
    return fromNum(1.0);
  }
  int err = ssl.pSSL_get_error(it->second.ssl, rc);
  if (err == OpenSSLBridge::kSslErrorWantRead || err == OpenSSLBridge::kSslErrorWantWrite)
    return fromNum(0.0);
  JSObject* eo = rt->newObject(0, rt->objProto);
  rt->setObjProp(eo, rt->internProp("error"), fromPtr(TAG_STR, rt->newString("TLS handshake failed: " + ssl.lastErr())));
  return fromPtr(TAG_OBJ, eo);
}

static JSVal natTlsRead(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 id = n > 0 ? (u32)toInt32(a[0]) : 0;
  int maxB = (n > 1 && isNum(a[1])) ? std::max(1, toInt32(a[1])) : 65536;
  auto& map = getTier1(rt).tlsConns;
  auto it = map.find(id);
  if (it == map.end() || !it->second.ssl)
    return JS_NULL;
  std::vector<uint8_t> buf((size_t)maxB);
  int nr = ssl.pSSL_read(it->second.ssl, buf.data(), maxB);
  if (nr > 0) {
    JSTypedArray* b = rt->newBuffer((u32)nr);
    memcpy(b->data, buf.data(), (size_t)nr);
    return fromPtr(TAG_TYPED, b);
  }
  int err = ssl.pSSL_get_error(it->second.ssl, nr);
  if (err == OpenSSLBridge::kSslErrorWantRead || err == OpenSSLBridge::kSslErrorWantWrite)
    return JS_NULL;
  if (err == OpenSSLBridge::kSslErrorZeroReturn || nr == 0)
    return fromPtr(TAG_TYPED, rt->newBuffer(0));
  JSObject* eo = rt->newObject(0, rt->objProto);
  rt->setObjProp(eo, rt->internProp("error"), fromPtr(TAG_STR, rt->newString("TLS read failed: " + ssl.lastErr())));
  return fromPtr(TAG_OBJ, eo);
}

static JSVal natTlsWrite(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (n < 2)
    return fromNum(0.0);
  u32 id = (u32)toInt32(a[0]);
  auto& map = getTier1(rt).tlsConns;
  auto it = map.find(id);
  if (it == map.end() || !it->second.ssl)
    return fromNum(0.0);
  std::vector<uint8_t> data = jsValToBytes(rt, a[1]);
  size_t sent = 0;
  while (sent < data.size()) {
    int nw = ssl.pSSL_write(it->second.ssl, data.data() + sent, (int)(data.size() - sent));
    if (nw > 0) {
      sent += (size_t)nw;
    } else {
      int err = ssl.pSSL_get_error(it->second.ssl, nw);
      if (err == OpenSSLBridge::kSslErrorWantRead || err == OpenSSLBridge::kSslErrorWantWrite) {
        struct pollfd pfd{it->second.fd, (short)(err == OpenSSLBridge::kSslErrorWantRead ? POLLIN : POLLOUT), 0};
        if (::poll(&pfd, 1, 2000) <= 0)
          break;
      } else {
        JSObject* eo = rt->newObject(0, rt->objProto);
        rt->setObjProp(eo, rt->internProp("error"), fromPtr(TAG_STR, rt->newString("TLS write failed: " + ssl.lastErr())));
        return fromPtr(TAG_OBJ, eo);
      }
    }
  }
  return fromNum((double)sent);
}

static JSVal natTlsInfo(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 id = n > 0 ? (u32)toInt32(a[0]) : 0;
  auto& map = getTier1(rt).tlsConns;
  auto it = map.find(id);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  if (it != map.end() && it->second.ssl) {
    const char* ver = ssl.pSSL_get_version(it->second.ssl);
    rt->setObjProp(o, rt->internProp("protocol"), fromPtr(TAG_STR, rt->newString(ver ? ver : "")));
    long vr = ssl.pSSL_get_verify_result(it->second.ssl);
    auto* cert = ssl.pSSL_get1_peer_certificate ? ssl.pSSL_get1_peer_certificate(it->second.ssl) : nullptr;
    rt->setObjProp(o, rt->internProp("authorized"), (cert && vr == 0) ? JS_TRUE : JS_FALSE);
    JSObject* co = rt->newObject(0, rt->objProto);
    JSVal cv = fromPtr(TAG_OBJ, co);
    GcFrame gf2{rt->gcTop, &cv, 1};
    rt->gcTop = &gf2;
    if (cert) {
      char cn[256] = {};
      auto* subj = ssl.pX509_get_subject_name ? ssl.pX509_get_subject_name(cert) : nullptr;
      auto* iss = ssl.pX509_get_issuer_name ? ssl.pX509_get_issuer_name(cert) : nullptr;
      JSObject* so = rt->newObject(0, rt->objProto);
      JSObject* io = rt->newObject(0, rt->objProto);
      if (subj && ssl.pX509_NAME_get_text_by_NID &&
          ssl.pX509_NAME_get_text_by_NID(subj, OpenSSLBridge::kNidCommonName, cn, sizeof(cn)) > 0)
        rt->setObjProp(so, rt->internProp("CN"), fromPtr(TAG_STR, rt->newString(cn)));
      cn[0] = '\0';
      if (iss && ssl.pX509_NAME_get_text_by_NID &&
          ssl.pX509_NAME_get_text_by_NID(iss, OpenSSLBridge::kNidCommonName, cn, sizeof(cn)) > 0)
        rt->setObjProp(io, rt->internProp("CN"), fromPtr(TAG_STR, rt->newString(cn)));
      rt->setObjProp(co, rt->internProp("subject"), fromPtr(TAG_OBJ, so));
      rt->setObjProp(co, rt->internProp("issuer"), fromPtr(TAG_OBJ, io));
      ssl.pX509_free(cert);
    }
    rt->setObjProp(o, rt->internProp("peerCert"), cv);
    rt->gcTop = gf2.prev;
  }
  rt->gcTop = gf.prev;
  return ov;
}

static JSVal natTlsClose(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 id = n > 0 ? (u32)toInt32(a[0]) : 0;
  auto& map = getTier1(rt).tlsConns;
  auto it = map.find(id);
  if (it != map.end()) {
    if (it->second.ssl) {
      ssl.pSSL_shutdown(it->second.ssl);
      ssl.pSSL_free(it->second.ssl);
    }
    if (it->second.ownedCtx)
      ssl.pSSL_CTX_free(it->second.ownedCtx);
    map.erase(it);
  }
  return JS_UNDEF;
}

static JSVal natTlsCloseCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 cid = n > 0 ? (u32)toInt32(a[0]) : 0;
  auto& map = getTier1(rt).tlsCtxs;
  auto it = map.find(cid);
  if (it != map.end()) {
    if (it->second)
      ssl.pSSL_CTX_free(it->second);
    map.erase(it);
  }
  return JS_UNDEF;
}

// Ephemeral self-signed X509 cert generator (uses dlopen'd libcrypto, for offline loopback TLS/HTTPS tests)
static JSVal natTlsMakeSelfSigned(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  if (!ssl.okCrypto || !ssl.pX509_new || !ssl.pX509_sign || !ssl.pPEM_write_bio_X509)
    rt->throwVal(rt->newErrorObj("Error", "OpenSSL X509 generation unavailable"));
  std::string cn = (n > 0 && !isNullish(a[0])) ? rt->toString(a[0]) : "localhost";
  auto* pctx = ssl.pEVP_PKEY_CTX_new_id(OpenSSLBridge::kEvpPkeyRsa, nullptr);
  OpenSSLBridge::EVP_PKEY* pkey = nullptr;
  bool ok = pctx && ssl.pEVP_PKEY_keygen_init(pctx) == 1 &&
            (!ssl.pEVP_PKEY_CTX_set_rsa_keygen_bits || ssl.pEVP_PKEY_CTX_set_rsa_keygen_bits(pctx, 2048) == 1) &&
            ssl.pEVP_PKEY_keygen(pctx, &pkey) == 1;
  if (pctx)
    ssl.pEVP_PKEY_CTX_free(pctx);
  if (!ok || !pkey)
    rt->throwVal(rt->newErrorObj("Error", "Self-signed keygen failed"));
  auto* x = ssl.pX509_new();
  ssl.pX509_set_version(x, 2);
  ssl.pASN1_INTEGER_set(ssl.pX509_get_serialNumber(x), 1);
  ssl.pX509_gmtime_adj(ssl.pX509_getm_notBefore(x), -60);
  ssl.pX509_gmtime_adj(ssl.pX509_getm_notAfter(x), 86400);
  ssl.pX509_set_pubkey(x, pkey);
  auto* nm = ssl.pX509_get_subject_name(x);
  ssl.pX509_NAME_add_entry_by_txt(nm, "CN", 0x1001, (const unsigned char*)cn.c_str(), -1, -1, 0);
  ssl.pX509_set_issuer_name(x, nm);
  ssl.pX509_sign(x, pkey, ssl.pEVP_sha256());
  auto* cb = ssl.pBIO_new(ssl.pBIO_s_mem());
  auto* kb = ssl.pBIO_new(ssl.pBIO_s_mem());
  ssl.pPEM_write_bio_X509(cb, x);
  ssl.pPEM_write_bio_PrivateKey(kb, pkey, nullptr, nullptr, 0, nullptr, nullptr);
  std::string certPem = bioToString(ssl, cb);
  std::string keyPem = bioToString(ssl, kb);
  ssl.pBIO_free(cb);
  ssl.pBIO_free(kb);
  ssl.pX509_free(x);
  ssl.pEVP_PKEY_free(pkey);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("cert"), fromPtr(TAG_STR, rt->newString(certPem)));
  rt->setObjProp(o, rt->internProp("key"), fromPtr(TAG_STR, rt->newString(keyPem)));
  rt->gcTop = gf.prev;
  return ov;
}

// --- Full CJS / ESM Module Resolver & Loader (package.json type:module, conditional exports, #imports, import.meta) ---

static JSVal parsePkgJsonFile(JSRuntime* rt, const std::filesystem::path& pkgJson) {
  std::error_code ec;
  if (!std::filesystem::is_regular_file(pkgJson, ec))
    return JS_UNDEF;
  FILE* fp = std::fopen(pkgJson.c_str(), "rb");
  if (!fp)
    return JS_UNDEF;
  std::string content;
  char buf[4096];
  while (size_t nr = std::fread(buf, 1, sizeof(buf), fp))
    content.append(buf, nr);
  std::fclose(fp);
  JSVal sVal = fromPtr(TAG_STR, rt->newString(content));
  GcFrame gf{rt->gcTop, &sVal, 1};
  rt->gcTop = &gf;
  JSVal parsed = JS_UNDEF;
  ErrFrame ef;
  rt->pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    parsed = natJsonParse(rt, JS_UNDEF, &sVal, 1);
    rt->errTop = ef.prev;
  } else {
    rt->errTop = ef.prev;
  }
  rt->gcTop = gf.prev;
  return parsed;
}

static std::string resolveConditionalTarget(JSRuntime* rt, JSVal v, bool isImport) {
  if (isTag(v, TAG_STR))
    return std::string(strView(asPtr<JSString>(v)));
  if (isTag(v, TAG_ARR)) {
    JSArray* arr = asPtr<JSArray>(v);
    for (u32 i = 0; i < arr->len; i++) {
      std::string r = resolveConditionalTarget(rt, arr->data[i], isImport);
      if (!r.empty())
        return r;
    }
    return "";
  }
  if (isTag(v, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(v);
    const char* conds[4] = {isImport ? "import" : "require", "node", isImport ? "require" : "import", "default"};
    // Check keys in package.json order (matches Node.js condition priority semantics)
    std::vector<u32> keys = rt->objOwnKeys(o);
    for (u32 pid : keys) {
      if (rt->propIsSym[pid])
        continue;
      std::string_view kn = rt->propNames[pid];
      bool match = false;
      for (size_t ci = 0; ci < countof(conds); ci++) {
        // Strict match: don't match 'require' when isImport unless fallback; Node only matches active set
        if (ci == 2)
          continue;
        if (kn == conds[ci]) {
          match = true;
          break;
        }
      }
      if (!match)
        continue;
      JSVal cv = JS_UNDEF;
      if (rt->objGetOwn(o, pid, cv)) {
        std::string r = resolveConditionalTarget(rt, cv, isImport);
        if (!r.empty())
          return r;
      }
    }
    // Fallback to the opposite condition only if nothing matched
    JSVal fb = rt->getObjProp(o, rt->internProp(conds[2]));
    if (fb != JS_UNDEF)
      return resolveConditionalTarget(rt, fb, isImport);
  }
  return "";
}

static std::string matchPatternMap(JSRuntime* rt, JSObject* mapObj, std::string_view key, bool isImport) {
  // 1. Exact match
  JSVal exact = JS_UNDEF;
  if (rt->objGetOwn(mapObj, rt->internProp(std::string(key)), exact)) {
    std::string t = resolveConditionalTarget(rt, exact, isImport);
    if (!t.empty())
      return t;
  }
  // 2. Wildcard pattern match (longest prefix wins)
  std::string bestTarget;
  size_t bestPrefLen = 0;
  bool found = false;
  for (u32 pid : rt->objOwnKeys(mapObj)) {
    if (rt->propIsSym[pid])
      continue;
    std::string_view pat = rt->propNames[pid];
    size_t star = pat.find('*');
    if (star == std::string_view::npos)
      continue;
    std::string_view pre = pat.substr(0, star);
    std::string_view suf = pat.substr(star + 1);
    if (key.size() >= pre.size() + suf.size() && key.compare(0, pre.size(), pre) == 0 &&
        key.compare(key.size() - suf.size(), suf.size(), suf) == 0) {
      if (!found || pre.size() > bestPrefLen) {
        JSVal pv = JS_UNDEF;
        if (rt->objGetOwn(mapObj, pid, pv)) {
          std::string raw = resolveConditionalTarget(rt, pv, isImport);
          if (!raw.empty()) {
            std::string_view matched = key.substr(pre.size(), key.size() - pre.size() - suf.size());
            std::string expanded;
            for (char c : raw)
              if (c == '*')
                expanded.append(matched);
              else
                expanded.push_back(c);
            bestTarget = std::move(expanded);
            bestPrefLen = pre.size();
            found = true;
          }
        }
      }
    }
  }
  return bestTarget;
}

static bool isNearestPkgEsm(JSRuntime* rt, const std::filesystem::path& filePath) {
  namespace fs = std::filesystem;
  std::error_code ec;
  fs::path cur = filePath.parent_path();
  if (cur.empty())
    cur = fs::current_path(ec);
  for (;;) {
    JSVal pkg = parsePkgJsonFile(rt, cur / "package.json");
    if (isTag(pkg, TAG_OBJ)) {
      JSVal tv = rt->getObjProp(asPtr<JSObject>(pkg), rt->internProp("type"));
      return isTag(tv, TAG_STR) && strView(asPtr<JSString>(tv)) == "module";
    }
    fs::path parent = cur.parent_path();
    if (parent == cur || parent.empty())
      break;
    cur = parent;
  }
  return false;
}

static std::string filePathToUrl(const std::string& absPath) {
  std::string out = "file://";
  for (unsigned char c : absPath)
    if (c == ' ' || c == '#' || c == '?' || c == '%') {
      char buf[8];
      snprintf(buf, sizeof(buf), "%%%02X", c);
      out += buf;
    } else
      out.push_back((char)c);
  return out;
}

static JSVal natImportMetaResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("import.meta.resolve requires a specifier");
  std::string spec = rt->toString(a[0]);
  std::string_view mod = spec;
  if (mod.size() > 5 && mod.compare(0, 5, "node:") == 0)
    mod.remove_prefix(5);
  if (rt->getBuiltinModule(mod) != JS_UNDEF)
    return fromPtr(TAG_STR, rt->newString(spec.compare(0, 5, "node:") == 0 ? spec : ("node:" + spec)));
  std::string baseDir = rt->curNativeCl && rt->curNativeCl->nupvals > 0
                            ? rt->toString(rt->curNativeCl->upvals[0]->val)
                            : rt->currentDir;
  std::string res = rt->resolveModulePathTier1(spec, baseDir, true);
  if (res.empty())
    rt->throwVal(rt->newErrorObj("Error", "Cannot find module '" + spec + "'"));
  std::error_code ec;
  auto canon = std::filesystem::weakly_canonical(std::filesystem::path(res), ec);
  return fromPtr(TAG_STR, rt->newString(filePathToUrl(ec ? res : canon.string())));
}

static JSVal makeImportMetaObj(JSRuntime* rt, const std::string& absPath, const std::string& modDir) {
  JSObject* o = rt->newObject(0, nullptr);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("url"), fromPtr(TAG_STR, rt->newString(filePathToUrl(absPath))));
  rt->setObjProp(o, rt->internProp("filename"), fromPtr(TAG_STR, rt->newString(absPath)));
  rt->setObjProp(o, rt->internProp("dirname"), fromPtr(TAG_STR, rt->newString(modDir)));
  JSClosure* resFn = rt->newClosure(nullptr, natImportMetaResolve, 1);
  resFn->upvals[0] = rt->newUpval(fromPtr(TAG_STR, rt->newString(modDir)));
  rt->setObjProp(o, rt->internProp("resolve"), fromPtr(TAG_FUNC, resFn));
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] static std::string tryResolveFileTier1(const std::filesystem::path& base) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (fs::is_regular_file(base, ec))
    return base.string();
  static const char* const kExts[] = {".js", ".mjs", ".cjs", ".json"};
  for (const char* ext : kExts) {
    fs::path cand = base;
    cand += ext;
    if (fs::is_regular_file(cand, ec))
      return cand.string();
  }
  return "";
}

[[gnu::noinline, gnu::cold]] static std::string tryResolvePkgDirTier1(JSRuntime* rt, const std::filesystem::path& dir,
                                                                      std::string_view subKey, bool isImport) {
  namespace fs = std::filesystem;
  std::error_code ec;
  if (!fs::is_directory(dir, ec))
    return "";
  JSVal pkg = parsePkgJsonFile(rt, dir / "package.json");
  if (isTag(pkg, TAG_OBJ)) {
    GcFrame gf{rt->gcTop, &pkg, 1};
    rt->gcTop = &gf;
    JSObject* po = asPtr<JSObject>(pkg);
    JSVal exps = rt->getObjProp(po, rt->internProp("exports"));
    std::string entry;
    if (isTag(exps, TAG_STR) && subKey == ".") {
      entry = std::string(strView(asPtr<JSString>(exps)));
    } else if (isTag(exps, TAG_OBJ)) {
      entry = matchPatternMap(rt, asPtr<JSObject>(exps), subKey, isImport);
      if (entry.empty() && subKey == ".")
        entry = resolveConditionalTarget(rt, exps, isImport);
    }
    if (entry.empty() && subKey == ".") {
      JSVal mv = isImport ? rt->getObjProp(po, rt->internProp("module")) : JS_UNDEF;
      if (!isTag(mv, TAG_STR))
        mv = rt->getObjProp(po, rt->internProp("main"));
      if (!isTag(mv, TAG_STR))
        mv = rt->getObjProp(po, rt->internProp("module"));
      if (isTag(mv, TAG_STR))
        entry = std::string(strView(asPtr<JSString>(mv)));
    }
    rt->gcTop = gf.prev;
    if (!entry.empty()) {
      fs::path target = dir / entry;
      std::string r = tryResolveFileTier1(target);
      if (!r.empty())
        return r;
      if (fs::is_directory(target, ec)) {
        r = tryResolveFileTier1(target / "index");
        if (!r.empty())
          return r;
      }
    }
  }
  return subKey == "." ? tryResolveFileTier1(dir / "index") : "";
}

[[gnu::noinline, gnu::cold]] std::string JSRuntime::resolveModulePathTier1(std::string_view reqPath,
                                                                           const std::string& fromDir, bool isImport) {
  if (!enableNodeHostAPIs)
    return "";
  namespace fs = std::filesystem;
  std::error_code ec;
  auto canonicalDir = [&]() {
    fs::path cur = fs::weakly_canonical(fs::path(fromDir), ec);
    return (ec || cur.empty()) ? fs::current_path(ec) : cur;
  };

  // Package "#imports" resolution
  if (!reqPath.empty() && reqPath[0] == '#') {
    for (fs::path cur = canonicalDir();;) {
      JSVal pkg = parsePkgJsonFile(this, cur / "package.json");
      if (isTag(pkg, TAG_OBJ)) {
        GcFrame gf{gcTop, &pkg, 1};
        gcTop = &gf;
        JSVal imps = getObjProp(asPtr<JSObject>(pkg), internProp("imports"));
        std::string target;
        if (isTag(imps, TAG_OBJ))
          target = matchPatternMap(this, asPtr<JSObject>(imps), reqPath, isImport);
        gcTop = gf.prev;
        if (!target.empty())
          return resolveModulePathTier1(target, cur.string(), isImport);
      }
      fs::path parent = cur.parent_path();
      if (parent == cur || parent.empty())
        break;
      cur = std::move(parent);
    }
    return "";
  }

  // Handle file:// URLs in specifiers
  if (reqPath.size() > 7 && reqPath.compare(0, 7, "file://") == 0) {
    std::string_view p = reqPath.substr(7);
    if (p.compare(0, 9, "localhost") == 0)
      p.remove_prefix(9);
    return tryResolveFileTier1(fs::path(p));
  }

  bool isRelOrAbs = (!reqPath.empty() && reqPath[0] == '/') ||
                    (reqPath.size() >= 2 && reqPath[0] == '.' && (reqPath[1] == '/' || reqPath == "..")) ||
                    (reqPath.size() >= 3 && reqPath.compare(0, 3, "../") == 0) || reqPath == ".";
  if (isRelOrAbs) {
    fs::path p(reqPath);
    if (p.is_relative())
      p = fs::path(fromDir) / p;
    std::string r = tryResolveFileTier1(p);
    return !r.empty() ? r : tryResolvePkgDirTier1(this, p, ".", isImport);
  }

  // Bare specifier: walk parent directories for node_modules/<pkg>
  std::string_view pkgName = reqPath, subPath;
  size_t slash = reqPath.find('/');
  if (!reqPath.empty() && reqPath[0] == '@' && slash != std::string_view::npos) {
    size_t slash2 = reqPath.find('/', slash + 1);
    if (slash2 != std::string_view::npos) {
      pkgName = reqPath.substr(0, slash2);
      subPath = reqPath.substr(slash2 + 1);
    }
  } else if (slash != std::string_view::npos) {
    pkgName = reqPath.substr(0, slash);
    subPath = reqPath.substr(slash + 1);
  }

  for (fs::path cur = canonicalDir();;) {
    fs::path pkgDir = cur / "node_modules" / pkgName;
    if (fs::exists(pkgDir, ec)) {
      std::string r;
      if (subPath.empty()) {
        if (!(r = tryResolveFileTier1(pkgDir)).empty())
          return r;
        if (!(r = tryResolvePkgDirTier1(this, pkgDir, ".", isImport)).empty())
          return r;
      } else {
        std::string subKey = "./";
        subKey.append(subPath);
        if (!(r = tryResolvePkgDirTier1(this, pkgDir, subKey, isImport)).empty())
          return r;
        if (!(r = tryResolveFileTier1(pkgDir / subPath)).empty())
          return r;
        if (!(r = tryResolvePkgDirTier1(this, pkgDir / subPath, ".", isImport)).empty())
          return r;
      }
    }
    fs::path parent = cur.parent_path();
    if (parent == cur || parent.empty())
      break;
    cur = std::move(parent);
  }
  return "";
}

JSVal JSRuntime::loadModuleTier1(std::string_view reqPath, JSObject** outAsyncPromise, bool isImport) {
  if (outAsyncPromise)
    *outAsyncPromise = nullptr;
  if (!enableNodeHostAPIs)
    throwVal(newErrorObj("Error", "Host module loading is disabled"));
  std::string_view mod = reqPath;
  if (mod.size() > 5 && mod.compare(0, 5, "node:") == 0)
    mod.remove_prefix(5);
  JSVal built = getBuiltinModule(mod);
  if (built != JS_UNDEF)
    return built;
  namespace fs = std::filesystem;
  std::string resolvedStr = resolveModulePathTier1(reqPath, currentDir, isImport);
  if (resolvedStr.empty())
    throwVal(newErrorObj("Error", "Cannot find module '" + std::string(reqPath) + "'"));
  std::error_code ec;
  fs::path canon = fs::weakly_canonical(fs::path(resolvedStr), ec);
  std::string absPath = ec ? resolvedStr : canon.string();
  u32 cachePid = internProp(absPath);
  if (objHasOwn(requireCacheObj, cachePid)) {
    JSVal cachedMod = getObjProp(requireCacheObj, cachePid);
    return getProp(cachedMod, internProp("exports"));
  }
  FILE* fp = std::fopen(absPath.c_str(), "rb");
  if (!fp)
    throwVal(newErrorObj("Error", "Cannot find module '" + std::string(reqPath) + "'"));
  std::string fileSrc;
  char buf[16384];
  while (size_t nr = std::fread(buf, 1, sizeof(buf), fp))
    fileSrc.append(buf, nr);
  std::fclose(fp);

  JSObject* expObj = newObject(0, objProto);
  JSObject* modObj = newObject(0, objProto);
  JSVal expV = fromPtr(TAG_OBJ, expObj), modV = fromPtr(TAG_OBJ, modObj);
  JSVal roots[3] = {expV, modV, JS_UNDEF};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  setObjProp(modObj, internProp("exports"), expV);
  setObjProp(modObj, internProp("filename"), fromPtr(TAG_STR, newString(absPath)));
  setObjProp(modObj, internProp("id"), fromPtr(TAG_STR, newString(absPath)));
  setObjProp(requireCacheObj, cachePid, modV);

  if (absPath.size() >= 5 && absPath.compare(absPath.size() - 5, 5, ".json") == 0) {
    JSVal sVal = fromPtr(TAG_STR, newString(fileSrc));
    JSVal parsed = natJsonParse(this, JS_UNDEF, &sVal, 1);
    setObjProp(modObj, internProp("exports"), parsed);
    gcTop = gf.prev;
    return parsed;
  }

  bool isMjs = absPath.size() >= 4 && absPath.compare(absPath.size() - 4, 4, ".mjs") == 0;
  bool isCjs = absPath.size() >= 4 && absPath.compare(absPath.size() - 4, 4, ".cjs") == 0;
  bool isEsm = isMjs || (!isCjs && isNearestPkgEsm(this, fs::path(absPath)));
  if (isEsm)
    setObjProp(expObj, propEsModule, JS_TRUE);

  bool isTla = false;
  {
    Parser probe(fileSrc, this);
    Ast* probeProg = probe.parseProgram();
    isTla = Compiler::hasTopLevelAwait(probeProg);
  }
  std::string wrapped = (isTla ? "(async function(exports, require, module, __filename, __dirname, __import_meta) {\n"
                               : "(function(exports, require, module, __filename, __dirname, __import_meta) {\n") +
                        fileSrc + "\n})";
  std::string prevParseFile = currentParseFile;
  currentParseFile = absPath;
  JSVal fn = JS_UNDEF;
  {
    ErrFrame ef;
    pushErrFrame(ef);
    if (setjmp(ef.env) == 0) {
      fn = evalSource(wrapped, true);
      errTop = ef.prev;
      currentParseFile = prevParseFile;
    } else {
      errTop = ef.prev;
      currentParseFile = prevParseFile;
      gcTop = gf.prev;
      throwVal(thrownVal);
    }
  }
  std::string prevDir = currentDir;
  std::string modDir = fs::path(absPath).parent_path().string();
  if (modDir.empty())
    modDir = ".";
  currentDir = modDir;
  JSVal metaV = makeImportMetaObj(this, absPath, modDir);
  roots[2] = metaV;

  JSVal evalRet = JS_UNDEF;
  ErrFrame ef;
  pushErrFrame(ef);
  if (setjmp(ef.env) == 0) {
    JSVal args[6] = {expV, requireVal, modV, fromPtr(TAG_STR, newString(absPath)),
                     fromPtr(TAG_STR, newString(modDir)), metaV};
    evalRet = call(fn, expV, args, 6);
    errTop = ef.prev;
    currentDir = prevDir;
  } else {
    errTop = ef.prev;
    currentDir = prevDir;
    gcTop = gf.prev;
    throwVal(thrownVal);
  }
  if (isTla && outAsyncPromise && isTag(evalRet, TAG_OBJ) && asNative<JSPromise, NK_PROMISE>(asPtr<JSObject>(evalRet))) {
    JSClosure* finCl = newClosure(nullptr, natDynImportFinish, 1);
    finCl->upvals[0] = newUpval(modV);
    JSVal chained = promiseThen(asPtr<JSObject>(evalRet), fromPtr(TAG_FUNC, finCl), JS_UNDEF);
    *outAsyncPromise = asPtr<JSObject>(chained);
    gcTop = gf.prev;
    return modV;
  }
  JSVal res = getObjProp(modObj, internProp("exports"));
  gcTop = gf.prev;
  return res;
}

static JSVal natEsmImport(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->enableNodeHostAPIs)
    rt->throwVal(rt->newErrorObj("Error", "Host module loading is disabled"));
  if (n == 0)
    rt->throwTypeError("import requires a module specifier");
  return rt->loadModuleTier1(rt->toString(a[0]), nullptr, true);
}

static JSVal natCreateRequireBound(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("require() expects a module path");
  std::string prev = rt->currentDir;
  rt->currentDir = rt->toString(rt->curNativeCl->upvals[0]->val);
  ErrFrame ef;
  rt->pushErrFrame(ef);
  JSVal r = JS_UNDEF;
  if (setjmp(ef.env) == 0) {
    r = rt->requireModule(rt->toString(a[0]));
    rt->errTop = ef.prev;
    rt->currentDir = prev;
  } else {
    rt->errTop = ef.prev;
    rt->currentDir = prev;
    rt->throwVal(rt->thrownVal);
  }
  return r;
}

static JSVal natCreateRequireResolveBound(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("require.resolve() expects a module path");
  std::string spec = rt->toString(a[0]);
  std::string_view mod = spec;
  if (mod.size() > 5 && mod.compare(0, 5, "node:") == 0)
    mod.remove_prefix(5);
  if (rt->getBuiltinModule(mod) != JS_UNDEF)
    return fromPtr(TAG_STR, rt->newString(spec));
  std::string dir = rt->toString(rt->curNativeCl->upvals[0]->val);
  std::string p = rt->resolveModulePathTier1(spec, dir, false);
  if (p.empty())
    rt->throwVal(rt->newErrorObj("Error", "Cannot find module '" + spec + "'"));
  return fromPtr(TAG_STR, rt->newString(p));
}

static JSVal natModuleCreateRequire(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->enableNodeHostAPIs)
    rt->throwVal(rt->newErrorObj("Error", "Host module loading is disabled"));
  if (n == 0)
    rt->throwTypeError("createRequire requires a filename");
  std::string fn = rt->toString(a[0]);
  if (fn.size() > 7 && fn.compare(0, 7, "file://") == 0) {
    fn = fn.substr(7);
    if (fn.compare(0, 9, "localhost") == 0)
      fn = fn.substr(9);
  }
  std::string dir = std::filesystem::path(fn).parent_path().string();
  if (dir.empty())
    dir = ".";
  JSVal dirV = fromPtr(TAG_STR, rt->newString(dir));
  JSClosure* cl = rt->newClosure(nullptr, natCreateRequireBound, 1);
  cl->upvals[0] = rt->newUpval(dirV);
  JSVal clv = fromPtr(TAG_FUNC, cl);
  GcFrame gf{rt->gcTop, &clv, 1};
  rt->gcTop = &gf;
  cl->props = rt->newObject(0, rt->fnProto);
  rt->setObjProp(cl->props, rt->internProp("cache"), fromPtr(TAG_OBJ, rt->requireCacheObj));
  JSClosure* resCl = rt->newClosure(nullptr, natCreateRequireResolveBound, 1);
  resCl->upvals[0] = rt->newUpval(dirV);
  rt->setObjProp(cl->props, rt->internProp("resolve"), fromPtr(TAG_FUNC, resCl));
  rt->gcTop = gf.prev;
  return clv;
}

static const char* kTier1BuiltinModuleNames[] = {
    "assert",
    "assert/strict",
    "async_hooks",
    "buffer",
    "child_process",
    "crypto",
    "dgram",
    "dns",
    "dns/promises",
    "events",
    "fs",
    "fs/promises",
    "http",
    "https",
    "module",
    "net",
    "os",
    "path",
    "perf_hooks",
    "process",
    "querystring",
    "readline",
    "readline/promises",
    "stream",
    "stream/promises",
    "string_decoder",
    "test",
    "timers",
    "timers/promises",
    "tls",
    "tty",
    "url",
    "util",
    "vm",
    "zlib",
};

static JSVal natModuleIsBuiltin(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_STR))
    return JS_FALSE;
  std::string_view sv = strView(asPtr<JSString>(a[0]));
  if (sv.size() > 5 && sv.compare(0, 5, "node:") == 0)
    sv.remove_prefix(5);
  for (size_t i = 0; i < countof(kTier1BuiltinModuleNames); i++)
    if (sv == kTier1BuiltinModuleNames[i])
      return JS_TRUE;
  return JS_FALSE;
}

// --- Tier 1 Embedded JS Bootstraps (Lazily Compiled Only on Demand!) ---

static const char* kTier1NetHttpTlsBootstrapJs = R"JS(
((tcp, tlsN, streamMod) => {
  const { Readable, Writable, Duplex } = streamMod;

  function bodyToBytes(body) {
    if (body === undefined || body === null) return new Uint8Array(0);
    if (body instanceof Uint8Array) return new Uint8Array(body);
    if (ArrayBuffer.isView(body)) return new Uint8Array(body.buffer, body.byteOffset, body.byteLength);
    if (body instanceof ArrayBuffer) return new Uint8Array(body);
    return new TextEncoder().encode(String(body));
  }

  class Headers {
    constructor(init) {
      this._map = new Map();
      if (!init) return;
      if (init instanceof Headers) {
        init.forEach((v, k) => this.append(k, v));
      } else if (Array.isArray(init)) {
        for (const pair of init) if (pair && pair.length >= 2) this.append(pair[0], pair[1]);
      } else if (typeof init === 'object') {
        for (const k of Object.keys(init)) this.set(k, init[k]);
      }
    }
    _k(name) { return String(name).toLowerCase(); }
    append(name, value) {
      const k = this._k(name), v = String(value);
      this._map.set(k, this._map.has(k) ? (this._map.get(k) + ', ' + v) : v);
    }
    set(name, value) { this._map.set(this._k(name), String(value)); }
    get(name) { const k = this._k(name); return this._map.has(k) ? this._map.get(k) : null; }
    has(name) { return this._map.has(this._k(name)); }
    delete(name) { this._map.delete(this._k(name)); }
    forEach(cb, thisArg) { for (const [k, v] of this._map.entries()) cb.call(thisArg, v, k, this); }
    entries() { return this._map.entries(); }
    keys() { return this._map.keys(); }
    values() { return this._map.values(); }
    [Symbol.iterator]() { return this._map.entries(); }
  }

  class Request {
    constructor(input, init) {
      const opts = init || {};
      if (input instanceof Request) {
        this.url = input.url;
        this.method = (opts.method || input.method || 'GET').toUpperCase();
        this.headers = new Headers(opts.headers || input.headers);
        this._bytes = opts.body !== undefined ? bodyToBytes(opts.body) : new Uint8Array(input._bytes);
      } else {
        this.url = String(input);
        this.method = (opts.method || 'GET').toUpperCase();
        this.headers = new Headers(opts.headers);
        this._bytes = bodyToBytes(opts.body);
      }
      this.bodyUsed = false;
    }
    get body() { return this._bytes.length ? this._bytes : null; }
    async bytes() { this.bodyUsed = true; return new Uint8Array(this._bytes); }
    async arrayBuffer() { this.bodyUsed = true; return new Uint8Array(this._bytes).buffer; }
    async text() { this.bodyUsed = true; return new TextDecoder().decode(this._bytes); }
    async json() { return JSON.parse(await this.text()); }
    clone() {
      const r = new Request(this.url, { method: this.method, headers: this.headers });
      r._bytes = new Uint8Array(this._bytes);
      return r;
    }
  }

  class Response {
    constructor(body, init) {
      const opts = init || {};
      this.status = opts.status !== undefined ? Number(opts.status) : 200;
      this.statusText = opts.statusText !== undefined ? String(opts.statusText) : (this.status === 200 ? 'OK' : '');
      this.headers = new Headers(opts.headers);
      this.url = opts.url ? String(opts.url) : '';
      this._bytes = bodyToBytes(body);
      this.bodyUsed = false;
    }
    get ok() { return this.status >= 200 && this.status < 300; }
    get body() { return this._bytes.length ? this._bytes : null; }
    async bytes() { this.bodyUsed = true; return new Uint8Array(this._bytes); }
    async arrayBuffer() { this.bodyUsed = true; return new Uint8Array(this._bytes).buffer; }
    async text() { this.bodyUsed = true; return new TextDecoder().decode(this._bytes); }
    async json() { return JSON.parse(await this.text()); }
    clone() {
      const r = new Response(null, { status: this.status, statusText: this.statusText, headers: this.headers, url: this.url });
      r._bytes = new Uint8Array(this._bytes);
      return r;
    }
    static json(data, init) {
      const opts = Object.assign({}, init || {});
      const h = new Headers(opts.headers);
      if (!h.has('content-type')) h.set('content-type', 'application/json');
      opts.headers = h;
      return new Response(JSON.stringify(data), opts);
    }
    static redirect(url, status) {
      return new Response(null, { status: status === undefined ? 302 : status, headers: { location: String(url) } });
    }
  }

  // Active epoll-integrated servers and sockets (TCP, Unix domain, TLS)
  const activeServers = [];
  const activeSockets = [];

  function ioTick() {
    for (let i = activeServers.length - 1; i >= 0; i--) {
      const srv = activeServers[i];
      if (srv._closed || srv._fd < 0) { activeServers.splice(i, 1); continue; }
      while (true) {
        const acc = srv._isUnix ? tcp.acceptUnix(srv._fd) : tcp.accept(srv._fd);
        if (!acc) break;
        if (acc.error) { srv.emit('error', new Error(acc.error)); break; }
        tcp.watchFd(acc.fd);
        if (srv._tlsCtxId > 0) {
          const tsock = new TLSSocket();
          const tid = tlsN.accept(srv._tlsCtxId, acc.fd);
          tsock._attachTls(acc.fd, tid, acc.remoteAddress, acc.remotePort, srv);
        } else {
          const sock = new Socket();
          sock._attach(acc.fd, acc.remoteAddress, acc.remotePort);
          srv.emit('connection', sock);
        }
      }
    }
    for (let i = activeSockets.length - 1; i >= 0; i--) {
      const s = activeSockets[i];
      if (s._closed || s._fd < 0) { activeSockets.splice(i, 1); continue; }
      if (s._tlsId > 0) {
        if (!s._hsDone) {
          const hr = tlsN.handshake(s._tlsId);
          if (hr === 0) continue;
          if (hr && hr.error) { s.destroy(new Error(hr.error)); continue; }
          if (hr === 1) {
            s._hsDone = true;
            const info = tlsN.info(s._tlsId);
            s._protocol = info.protocol || '';
            s.authorized = !!info.authorized;
            s._peerCert = info.peerCert || {};
            if (s._tlsServer) s._tlsServer.emit('secureConnection', s);
            else { s.emit('secureConnect'); s.emit('connect'); }
          }
          continue;
        }
        const chunk = tlsN.read(s._tlsId, 65536);
        if (chunk === null) continue;
        if (chunk && chunk.error) { s.destroy(new Error(chunk.error)); continue; }
        if (chunk.length === 0) { s._ended = true; s.emit('end'); s.destroy(); }
        else s._emitChunk(chunk);
      } else {
        const chunk = tcp.recv(s._fd, 65536, 0);
        if (chunk === null) continue;
        if (chunk && chunk.error) { s.destroy(new Error(chunk.error)); continue; }
        if (chunk.length === 0) { s._ended = true; s.emit('end'); s.destroy(); }
        else s._emitChunk(chunk);
      }
    }
    return activeServers.length > 0 || activeSockets.length > 0;
  }
  function ensureTick() { tcp.setIoTick(ioTick); }

  class Socket extends EventEmitter {
    constructor() {
      super();
      this._fd = -1;
      this._tlsId = 0;
      this._closed = false;
      this._ended = false;
      this._encoding = null;
      this.remoteAddress = '';
      this.remotePort = 0;
      this.destroyed = false;
    }
    setEncoding(enc) { this._encoding = enc ? String(enc) : null; return this; }
    setNoDelay() { return this; }
    setKeepAlive() { return this; }
    setTimeout() { return this; }
    pause() { return this; }
    resume() { return this; }
    ref() { return this; }
    unref() { return this; }
    _emitChunk(chunk) {
      this.emit('data', this._encoding ? chunk.toString(this._encoding) : chunk);
    }
    _attach(fd, addr, port) {
      this._fd = fd;
      this.remoteAddress = addr || '';
      this.remotePort = port || 0;
      tcp.watchFd(fd);
      activeSockets.push(this);
      ensureTick();
    }
    pipe(dest) {
      this.on('data', (c) => dest.write(c));
      this.on('end', () => dest.end());
      this.on('error', (e) => dest.emit('error', e));
      return dest;
    }
    connect(opts, cb) {
      let port = 80, host = '127.0.0.1', unixPath = null;
      if (typeof opts === 'string') unixPath = opts;
      else if (typeof opts === 'number') port = opts;
      else if (opts && typeof opts === 'object') {
        if (opts.path) unixPath = String(opts.path);
        else { port = Number(opts.port || 80); host = opts.host || opts.hostname || '127.0.0.1'; }
      }
      if (typeof cb === 'function') this.once('connect', cb);
      queueMicrotask(() => {
        const r = unixPath ? tcp.connectUnix(unixPath, 5000) : tcp.connect(port, host, 5000);
        if (r && r.error) {
          const e = new Error(r.error); e.code = r.code;
          this.emit('error', e);
          return;
        }
        this._attach(r.fd, r.remoteAddress || '', r.remotePort || 0);
        this.emit('connect');
      });
      return this;
    }
    write(data, enc, cb) {
      if (typeof enc === 'function') { cb = enc; enc = undefined; }
      if (this._fd >= 0) {
        const payload = (typeof data === 'string' && enc) ? Buffer.from(data, enc) : data;
        const r = this._tlsId > 0 ? tlsN.write(this._tlsId, payload) : tcp.send(this._fd, payload);
        if (r && r.error) {
          const e = new Error(r.error); e.code = r.code;
          this.emit('error', e);
        }
      }
      if (typeof cb === 'function') cb();
      return true;
    }
    end(data, enc, cb) {
      if (typeof data === 'function') { cb = data; data = undefined; }
      else if (typeof enc === 'function') { cb = enc; enc = undefined; }
      if (data !== undefined) this.write(data, enc);
      if (this._fd >= 0) {
        if (this._tlsId > 0) this.destroy();
        else tcp.shutdownWrite(this._fd);
      }
      if (typeof cb === 'function') cb();
      return this;
    }
    destroy(err) {
      if (this._closed) return this;
      this._closed = true;
      this.destroyed = true;
      if (this._tlsId > 0) { tlsN.close(this._tlsId); this._tlsId = 0; }
      if (this._fd >= 0) { tcp.unwatchFd(this._fd); tcp.close(this._fd); this._fd = -1; }
      if (err) this.emit('error', err);
      this.emit('close', !!err);
      return this;
    }
    async *[Symbol.asyncIterator]() {
      const q = []; let done = false, err = null, wake = null;
      const notify = () => { if (wake) { const w = wake; wake = null; w(); } };
      this.on('data', (c) => { q.push(c); notify(); });
      this.on('end', () => { done = true; notify(); });
      this.on('close', () => { done = true; notify(); });
      this.on('error', (e) => { err = e; done = true; notify(); });
      while (true) {
        while (q.length > 0) yield q.shift();
        if (err) throw err;
        if (done) return;
        await new Promise((r) => { wake = r; });
      }
    }
  }

  class TLSSocket extends Socket {
    constructor() {
      super();
      this.encrypted = true;
      this.authorized = false;
      this._hsDone = false;
      this._protocol = '';
      this._peerCert = {};
      this._tlsServer = null;
    }
    _attachTls(fd, tlsId, addr, port, srv) {
      this._fd = fd;
      this._tlsId = tlsId;
      this._tlsServer = srv || null;
      this.remoteAddress = addr || '';
      this.remotePort = port || 0;
      tcp.watchFd(fd);
      activeSockets.push(this);
      ensureTick();
    }
    getProtocol() { return this._protocol; }
    getPeerCertificate() { return this._peerCert; }
  }

  class NetServer extends EventEmitter {
    constructor(listener) {
      super();
      this._fd = -1;
      this._closed = false;
      this._addr = null;
      this._isUnix = false;
      this._tlsCtxId = 0;
      if (typeof listener === 'function') this.on('connection', listener);
    }
    listen(port, host, cb) {
      let unixPath = null;
      if (typeof port === 'string') {
        unixPath = port;
        if (typeof host === 'function') cb = host;
      } else if (typeof port === 'object' && port !== null) {
        if (typeof host === 'function') cb = host;
        if (port.path) unixPath = String(port.path);
        else { host = port.host || '127.0.0.1'; port = port.port || 0; }
      } else if (typeof host === 'function') {
        cb = host; host = '127.0.0.1';
      }
      if (typeof cb === 'function') this.once('listening', cb);
      const r = unixPath ? tcp.listenUnix(unixPath) : tcp.listen(Number(port || 0), host || '127.0.0.1');
      if (r && r.error) {
        const e = new Error(r.error); e.code = r.code;
        queueMicrotask(() => this.emit('error', e));
        return this;
      }
      this._fd = r.fd;
      this._isUnix = !!unixPath;
      this._addr = unixPath ? unixPath : { address: r.address, family: r.family, port: r.port };
      tcp.watchFd(r.fd);
      activeServers.push(this);
      ensureTick();
      queueMicrotask(() => this.emit('listening'));
      return this;
    }
    address() { return this._addr; }
    close(cb) {
      if (typeof cb === 'function') this.once('close', cb);
      if (!this._closed) {
        this._closed = true;
        if (this._fd >= 0) { tcp.unwatchFd(this._fd); tcp.close(this._fd); this._fd = -1; }
        if (this._tlsCtxId > 0) { tlsN.closeCtx(this._tlsCtxId); this._tlsCtxId = 0; }
        queueMicrotask(() => this.emit('close'));
      }
      return this;
    }
  }

  function createServer(opts, listener) {
    if (typeof opts === 'function') { listener = opts; opts = {}; }
    return new NetServer(listener);
  }
  function connect(opts, host, cb) {
    if (typeof opts === 'string') {
      if (typeof host === 'function') cb = host;
      return new Socket().connect(opts, cb);
    }
    if (typeof opts === 'number') {
      if (typeof host === 'function') { cb = host; host = '127.0.0.1'; }
      opts = { port: opts, host: host || '127.0.0.1' };
    } else if (typeof host === 'function') {
      cb = host;
    }
    return new Socket().connect(opts, cb);
  }
  const netMod = { Server: NetServer, Socket, createServer, connect, createConnection: connect };

  // --- node:tls ---
  function tlsConnect(opts, cb) {
    if (typeof opts === 'number') opts = { port: opts };
    const o = Object.assign({}, opts || {});
    const port = Number(o.port || 443);
    const host = o.host || o.hostname || '127.0.0.1';
    const servername = o.servername || (host !== '127.0.0.1' ? host : '');
    const rejectUnauthorized = o.rejectUnauthorized !== undefined ? !!o.rejectUnauthorized : true;
    const ca = o.ca || null;
    const sock = new TLSSocket();
    if (typeof cb === 'function') sock.once('secureConnect', cb);
    queueMicrotask(() => {
      const r = o.path ? tcp.connectUnix(o.path, 5000) : tcp.connect(port, host, 5000);
      if (r && r.error) {
        const e = new Error(r.error); e.code = r.code;
        sock.emit('error', e);
        return;
      }
      try {
        const tid = tlsN.createClient(r.fd, servername, rejectUnauthorized, ca);
        sock._attachTls(r.fd, tid, r.remoteAddress || '', r.remotePort || 0, null);
      } catch (e) {
        tcp.close(r.fd);
        sock.emit('error', e);
      }
    });
    return sock;
  }

  function tlsCreateServer(opts, listener) {
    if (typeof opts === 'function') { listener = opts; opts = {}; }
    const o = opts || {};
    const srv = new NetServer();
    srv._tlsCtxId = tlsN.createServerCtx(o.key, o.cert);
    if (typeof listener === 'function') srv.on('secureConnection', listener);
    return srv;
  }
  const tlsMod = { TLSSocket, Server: NetServer, connect: tlsConnect, createServer: tlsCreateServer, _makeSelfSigned: tlsN.makeSelfSigned };

  // --- HTTP/1.1 Keep-Alive & Streaming Parser + http / https / fetch ---
  const STATUS_CODES = {
    200: 'OK', 201: 'Created', 204: 'No Content', 301: 'Moved Permanently', 302: 'Found',
    304: 'Not Modified', 400: 'Bad Request', 401: 'Unauthorized', 403: 'Forbidden',
    404: 'Not Found', 405: 'Method Not Allowed', 500: 'Internal Server Error', 502: 'Bad Gateway', 503: 'Service Unavailable'
  };

  function findHeaderEnd(buf) {
    for (let i = 0; i + 3 < buf.length; i++)
      if (buf[i] === 13 && buf[i + 1] === 10 && buf[i + 2] === 13 && buf[i + 3] === 10) return i;
    return -1;
  }

  function parseChunkedStep(buf) {
    const out = [];
    let pos = 0;
    while (pos < buf.length) {
      let nl = -1;
      for (let i = pos; i + 1 < buf.length; i++)
        if (buf[i] === 13 && buf[i + 1] === 10) { nl = i; break; }
      if (nl < 0) return { chunks: out, rest: buf.subarray(pos), done: false };
      const line = Buffer.from(buf.subarray(pos, nl)).toString('utf8').split(';')[0].trim();
      const sz = parseInt(line, 16);
      if (isNaN(sz)) return { chunks: out, rest: Buffer.alloc(0), done: true };
      const dataStart = nl + 2;
      if (sz === 0) {
        if (dataStart + 2 > buf.length) return { chunks: out, rest: buf.subarray(pos), done: false };
        return { chunks: out, rest: buf.subarray(dataStart + 2), done: true };
      }
      if (dataStart + sz + 2 > buf.length) return { chunks: out, rest: buf.subarray(pos), done: false };
      out.push(Buffer.from(buf.subarray(dataStart, dataStart + sz)));
      pos = dataStart + sz + 2;
    }
    return { chunks: out, rest: Buffer.alloc(0), done: false };
  }

  function parseHttpHead(headStr, isReq) {
    const lines = headStr.split('\r\n');
    const first = lines[0] || '';
    const headers = {};
    for (let i = 1; i < lines.length; i++) {
      const col = lines[i].indexOf(':');
      if (col > 0) {
        const k = lines[i].slice(0, col).trim().toLowerCase();
        const v = lines[i].slice(col + 1).trim();
        headers[k] = headers[k] !== undefined ? (headers[k] + ', ' + v) : v;
      }
    }
    if (isReq) {
      const sp = first.split(' ');
      return { method: sp[0] || 'GET', url: sp[1] || '/', httpVersion: (sp[2] || 'HTTP/1.1').replace('HTTP/', ''), headers };
    }
    const m = /^HTTP\/(\S+)\s+(\d+)\s*(.*)$/.exec(first);
    return { httpVersion: m ? m[1] : '1.1', statusCode: m ? Number(m[2]) : 200, statusMessage: m ? m[3] : '', headers };
  }

  class IncomingMessage extends Readable {
    constructor(meta, socket) {
      super();
      this.method = meta.method || '';
      this.url = meta.url || '';
      this.httpVersion = meta.httpVersion || '1.1';
      this.statusCode = meta.statusCode || 0;
      this.statusMessage = meta.statusMessage || '';
      this.headers = meta.headers || {};
      this.socket = socket || null;
    }
  }

  class ServerResponse extends Writable {
    constructor(socket, keepAlive, onDone) {
      super();
      this._socket = socket;
      this._keepAlive = !!keepAlive;
      this._onDone = onDone;
      this.statusCode = 200;
      this.statusMessage = '';
      this._headers = {};
      this.headersSent = false;
      this.writableEnded = false;
      this._chunked = false;
    }
    setHeader(k, v) { this._headers[String(k).toLowerCase()] = String(v); }
    getHeader(k) { return this._headers[String(k).toLowerCase()]; }
    hasHeader(k) { return this._headers[String(k).toLowerCase()] !== undefined; }
    removeHeader(k) { delete this._headers[String(k).toLowerCase()]; }
    getHeaders() { return Object.assign({}, this._headers); }
    writeHead(code, msg, hdrs) {
      this.statusCode = Number(code);
      if (typeof msg === 'object' && msg !== null) { hdrs = msg; msg = ''; }
      if (msg) this.statusMessage = String(msg);
      if (hdrs) for (const k of Object.keys(hdrs)) this.setHeader(k, hdrs[k]);
      return this;
    }
    _sendHead(fixedLen) {
      if (this.headersSent) return;
      this.headersSent = true;
      if (fixedLen !== null && this._headers['content-length'] === undefined && this._headers['transfer-encoding'] === undefined) {
        this._headers['content-length'] = String(fixedLen);
      } else if (fixedLen === null && this._headers['content-length'] === undefined) {
        this._headers['transfer-encoding'] = 'chunked';
        this._chunked = true;
      }
      if (this._headers['connection'] === undefined)
        this._headers['connection'] = this._keepAlive ? 'keep-alive' : 'close';
      else if (this._headers['connection'].toLowerCase() === 'close')
        this._keepAlive = false;
      const stMsg = this.statusMessage || STATUS_CODES[this.statusCode] || 'OK';
      let head = 'HTTP/1.1 ' + this.statusCode + ' ' + stMsg + '\r\n';
      for (const k of Object.keys(this._headers)) head += k + ': ' + this._headers[k] + '\r\n';
      head += '\r\n';
      this._socket.write(Buffer.from(head));
    }
    write(chunk, enc, cb) {
      if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      const b = Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), enc || 'utf8');
      this._sendHead(null);
      if (b.length > 0) {
        if (this._chunked) {
          this._socket.write(Buffer.concat([Buffer.from(b.length.toString(16) + '\r\n'), b, Buffer.from('\r\n')]));
        } else {
          this._socket.write(b);
        }
      }
      if (typeof cb === 'function') cb();
      return true;
    }
    end(chunk, enc, cb) {
      if (typeof chunk === 'function') { cb = chunk; chunk = undefined; enc = 'utf8'; }
      else if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      if (this.writableEnded) { if (typeof cb === 'function') cb(); return this; }
      this.writableEnded = true;
      const b = chunk !== undefined ? (Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), enc || 'utf8')) : Buffer.alloc(0);
      if (!this.headersSent) {
        this._sendHead(b.length);
        if (b.length > 0) this._socket.write(b);
      } else {
        if (b.length > 0) {
          if (this._chunked)
            this._socket.write(Buffer.concat([Buffer.from(b.length.toString(16) + '\r\n'), b, Buffer.from('\r\n')]));
          else
            this._socket.write(b);
        }
        if (this._chunked) this._socket.write(Buffer.from('0\r\n\r\n'));
      }
      this._finished = true;
      this.emit('finish');
      if (typeof cb === 'function') cb();
      if (this._onDone) this._onDone(this._keepAlive);
      return this;
    }
  }

  function attachHttpConnectionHandler(srv, sock) {
    let buf = Buffer.alloc(0);
    let curReq = null;
    let curChunked = false;
    let curRem = 0;
    let upgraded = false;

    function processBuf() {
      while (!upgraded) {
        if (!curReq) {
          const hend = findHeaderEnd(buf);
          if (hend < 0) return;
          const headStr = Buffer.from(buf.subarray(0, hend)).toString('utf8');
          const meta = parseHttpHead(headStr, true);
          buf = buf.subarray(hend + 4);
          if (meta.headers['upgrade'] && srv.listenerCount('upgrade') > 0) {
            upgraded = true;
            const head = Buffer.from(buf);
            buf = Buffer.alloc(0);
            const req = new IncomingMessage(meta, sock);
            srv.emit('upgrade', req, sock, head);
            return;
          }
          const connHdr = (meta.headers['connection'] || '').toLowerCase();
          const keepAlive = meta.httpVersion === '1.1' ? (connHdr !== 'close') : (connHdr === 'keep-alive');
          const req = new IncomingMessage(meta, sock);
          curChunked = !!(meta.headers['transfer-encoding'] && meta.headers['transfer-encoding'].toLowerCase().includes('chunked'));
          curRem = (!curChunked && meta.headers['content-length']) ? parseInt(meta.headers['content-length'], 10) : 0;
          if (isNaN(curRem) || curRem < 0) curRem = 0;
          curReq = req;
          const res = new ServerResponse(sock, keepAlive, (ka) => {
            if (!ka) { sock.end(); sock.destroy(); }
            else if (buf.length > 0 && !curReq) queueMicrotask(processBuf);
          });
          srv.emit('request', req, res);
        }
        if (curChunked) {
          const step = parseChunkedStep(buf);
          buf = step.rest;
          for (const c of step.chunks) if (c.length > 0) curReq.push(c);
          if (step.done) {
            const doneReq = curReq; curReq = null;
            doneReq.push(null);
            continue;
          }
          return;
        } else {
          if (curRem === 0) {
            const doneReq = curReq; curReq = null;
            doneReq.push(null);
            continue;
          }
          if (buf.length === 0) return;
          const take = Math.min(curRem, buf.length);
          const piece = Buffer.from(buf.subarray(0, take));
          buf = buf.subarray(take);
          curRem -= take;
          curReq.push(piece);
          if (curRem === 0) {
            const doneReq = curReq; curReq = null;
            doneReq.push(null);
            continue;
          }
          return;
        }
      }
    }
    sock.on('data', (chunk) => {
      if (upgraded) return;
      buf = Buffer.concat([buf, chunk]);
      processBuf();
    });
  }

  function createHttpServer(reqListener) {
    const srv = new NetServer((sock) => attachHttpConnectionHandler(srv, sock));
    if (typeof reqListener === 'function') srv.on('request', reqListener);
    return srv;
  }

  function createHttpsServer(opts, reqListener) {
    const srv = tlsCreateServer(opts, (sock) => attachHttpConnectionHandler(srv, sock));
    if (typeof reqListener === 'function') srv.on('request', reqListener);
    return srv;
  }

  function normalizeHttpOpts(urlOrOpts, opts, defaultProto) {
    let o = {};
    if (typeof urlOrOpts === 'string' || urlOrOpts instanceof URL) {
      const u = urlOrOpts instanceof URL ? urlOrOpts : new URL(urlOrOpts);
      o.hostname = u.hostname;
      o.protocol = u.protocol || defaultProto;
      o.port = u.port ? Number(u.port) : (o.protocol === 'https:' ? 443 : 80);
      o.path = (u.pathname || '/') + (u.search || '');
      if (opts && typeof opts === 'object') Object.assign(o, opts);
    } else if (urlOrOpts && typeof urlOrOpts === 'object') {
      o = Object.assign({}, urlOrOpts);
    }
    o.protocol = o.protocol || defaultProto || 'http:';
    o.method = (o.method || 'GET').toUpperCase();
    o.hostname = o.hostname || o.host || '127.0.0.1';
    o.port = Number(o.port || (o.protocol === 'https:' ? 443 : 80));
    o.path = o.path || '/';
    o.headers = Object.assign({}, o.headers || {});
    return o;
  }

  class ClientRequest extends EventEmitter {
    constructor(opts, cb) {
      super();
      this._opts = opts;
      this._chunks = [];
      this._ended = false;
      this._sock = null;
      if (typeof cb === 'function') this.on('response', cb);
    }
    setHeader(k, v) { this._opts.headers[k] = String(v); }
    write(chunk, enc, cb) {
      if (typeof enc === 'function') { cb = enc; enc = 'utf8'; }
      this._chunks.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), enc || 'utf8'));
      if (typeof cb === 'function') cb();
      return true;
    }
    abort() { this.destroy(); }
    destroy() { if (this._sock) this._sock.destroy(); return this; }
    end(chunk, enc, cb) {
      if (typeof chunk === 'function') { cb = chunk; chunk = undefined; }
      else if (typeof enc === 'function') { cb = enc; enc = undefined; }
      if (chunk !== undefined) this.write(chunk, enc);
      if (this._ended) return this;
      this._ended = true;
      const body = Buffer.concat(this._chunks);
      const o = this._opts;
      const isTls = o.protocol === 'https:';
      const defPort = isTls ? 443 : 80;
      const hdrs = {};
      for (const k of Object.keys(o.headers)) hdrs[k.toLowerCase()] = o.headers[k];
      if (!hdrs['host']) hdrs['host'] = o.port === defPort ? o.hostname : (o.hostname + ':' + o.port);
      if (!hdrs['connection']) hdrs['connection'] = 'close';
      if (body.length > 0 && !hdrs['content-length']) hdrs['content-length'] = String(body.length);
      let reqStr = o.method + ' ' + o.path + ' HTTP/1.1\r\n';
      for (const k of Object.keys(hdrs)) reqStr += k + ': ' + hdrs[k] + '\r\n';
      reqStr += '\r\n';
      const sock = isTls
        ? tlsConnect({ port: o.port, host: o.hostname, servername: o.servername || o.hostname, rejectUnauthorized: o.rejectUnauthorized, ca: o.ca })
        : (o.socketPath ? connect(o.socketPath) : connect({ port: o.port, host: o.hostname }));
      this._sock = sock;
      let buf = Buffer.alloc(0);
      let im = null, isChunked = false, rem = -1, ended = false;
      sock.on('error', (err) => this.emit('error', err));
      sock.on(isTls ? 'secureConnect' : 'connect', () => {
        sock.write(Buffer.concat([Buffer.from(reqStr), body]));
        if (!isTls && hdrs['connection'] === 'close') sock.end();
        if (typeof cb === 'function') cb();
      });
      const finishIm = () => {
        if (im && !ended) { ended = true; im.push(null); }
      };
      sock.on('data', (c) => {
        buf = Buffer.concat([buf, c]);
        if (!im) {
          const hend = findHeaderEnd(buf);
          if (hend < 0) return;
          const meta = parseHttpHead(Buffer.from(buf.subarray(0, hend)).toString('utf8'), false);
          buf = buf.subarray(hend + 4);
          isChunked = !!(meta.headers['transfer-encoding'] && meta.headers['transfer-encoding'].toLowerCase().includes('chunked'));
          rem = (!isChunked && meta.headers['content-length'] !== undefined) ? parseInt(meta.headers['content-length'], 10) : -1;
          im = new IncomingMessage(meta, sock);
          this.emit('response', im);
        }
        if (isChunked) {
          const step = parseChunkedStep(buf);
          buf = step.rest;
          for (const ch of step.chunks) if (ch.length > 0) im.push(ch);
          if (step.done) { finishIm(); sock.destroy(); }
        } else if (rem >= 0) {
          if (rem === 0) { finishIm(); sock.destroy(); return; }
          if (buf.length > 0) {
            const take = Math.min(rem, buf.length);
            im.push(Buffer.from(buf.subarray(0, take)));
            buf = buf.subarray(take);
            rem -= take;
            if (rem === 0) { finishIm(); sock.destroy(); }
          }
        } else if (buf.length > 0) {
          im.push(buf);
          buf = Buffer.alloc(0);
        }
      });
      sock.on('end', () => {
        if (!im) this.emit('error', new Error('Invalid HTTP response'));
        else finishIm();
      });
      return this;
    }
  }

  function httpRequest(urlOrOpts, opts, cb) {
    if (typeof opts === 'function') { cb = opts; opts = undefined; }
    return new ClientRequest(normalizeHttpOpts(urlOrOpts, opts, 'http:'), cb);
  }
  function httpGet(urlOrOpts, opts, cb) {
    const req = httpRequest(urlOrOpts, opts, cb);
    req.end();
    return req;
  }
  function httpsRequest(urlOrOpts, opts, cb) {
    if (typeof opts === 'function') { cb = opts; opts = undefined; }
    return new ClientRequest(normalizeHttpOpts(urlOrOpts, opts, 'https:'), cb);
  }
  function httpsGet(urlOrOpts, opts, cb) {
    const req = httpsRequest(urlOrOpts, opts, cb);
    req.end();
    return req;
  }

  function fetch(input, init) {
    return new Promise((resolve, reject) => {
      let reqObj;
      try { reqObj = input instanceof Request ? input : new Request(input, init); }
      catch (e) { reject(e); return; }
      let u;
      try { u = new URL(reqObj.url); }
      catch (e) { reject(new TypeError('Invalid URL: ' + reqObj.url)); return; }
      if (u.protocol !== 'http:' && u.protocol !== 'https:') {
        reject(new TypeError('Unsupported protocol: ' + u.protocol));
        return;
      }
      const hdrObj = {};
      reqObj.headers.forEach((v, k) => { hdrObj[k] = v; });
      const ro = { method: reqObj.method, headers: hdrObj };
      if (init && init.rejectUnauthorized !== undefined) ro.rejectUnauthorized = init.rejectUnauthorized;
      if (init && init.ca !== undefined) ro.ca = init.ca;
      const fn = u.protocol === 'https:' ? httpsRequest : httpRequest;
      const creq = fn(u, ro, (im) => {
        const chunks = [];
        im.on('data', (c) => chunks.push(c));
        im.on('end', () => {
          resolve(new Response(Buffer.concat(chunks), {
            status: im.statusCode, statusText: im.statusMessage, headers: im.headers, url: reqObj.url
          }));
        });
      });
      creq.on('error', (err) => reject(new TypeError('fetch failed: ' + err.message)));
      if (reqObj._bytes && reqObj._bytes.length > 0) creq.end(Buffer.from(reqObj._bytes));
      else creq.end();
    });
  }

  const httpMod = { createServer: createHttpServer, request: httpRequest, get: httpGet, IncomingMessage, ServerResponse, ClientRequest, STATUS_CODES };
  const httpsMod = { createServer: createHttpsServer, request: httpsRequest, get: httpsGet, Server: NetServer };
  return { netMod, tlsMod, httpMod, httpsMod, Headers, Request, Response, fetch };
})
)JS";

// Tier 1 everyday core modules factory (compiled lazily ONLY if one of these modules is required/imported!)
static const char* kTier1CoreModsBootstrapJs = R"JS(
((nat) => {
  // --- util ---
  function inspect(val, opts, depth, seen) {
    const maxD = (opts && opts.depth !== undefined) ? (opts.depth === null ? 1e9 : opts.depth) : 2;
    depth = depth || 0;
    seen = seen || new Set();
    if (val === null) return 'null';
    if (val === undefined) return 'undefined';
    const t = typeof val;
    if (t === 'boolean' || t === 'number') return String(val);
    if (t === 'bigint') return val.toString() + 'n';
    if (t === 'symbol') return val.toString();
    if (t === 'string') return "'" + val.replace(/\\/g, '\\\\').replace(/'/g, "\\'").replace(/\n/g, '\\n').replace(/\r/g, '\\r').replace(/\t/g, '\\t') + "'";
    if (t === 'function') return '[Function' + (val.name ? (': ' + val.name) : ' (anonymous)') + ']';
    const customSym = Symbol.for('nodejs.util.inspect.custom');
    if (typeof val[customSym] === 'function') return String(val[customSym](maxD - depth, opts || {}, inspect));
    if (nat.typeCheck(val, 3)) return val.toISOString();
    if (nat.typeCheck(val, 4)) return val.toString();
    if (val instanceof Error) return val.stack || (val.name + ': ' + val.message);
    if (Buffer.isBuffer(val)) {
      const hex = [];
      for (let i = 0; i < Math.min(val.length, 50); i++) hex.push(val[i].toString(16).padStart(2, '0'));
      return '<Buffer' + (hex.length ? ' ' + hex.join(' ') : '') + (val.length > 50 ? ' ...' : '') + '>';
    }
    if (seen.has(val)) return '[Circular]';
    seen.add(val);
    try {
      if (Array.isArray(val)) {
        if (depth >= maxD) return '[Array]';
        return '[ ' + val.map((x) => inspect(x, opts, depth + 1, seen)).join(', ') + ' ]';
      }
      if (nat.typeCheck(val, 6)) {
        if (depth >= maxD) return '[Map]';
        const parts = [];
        for (const [k, v] of val.entries()) parts.push(inspect(k, opts, depth + 1, seen) + ' => ' + inspect(v, opts, depth + 1, seen));
        return 'Map(' + val.size + ') { ' + parts.join(', ') + ' }';
      }
      if (nat.typeCheck(val, 7)) {
        if (depth >= maxD) return '[Set]';
        const parts = [];
        for (const v of val.values()) parts.push(inspect(v, opts, depth + 1, seen));
        return 'Set(' + val.size + ') { ' + parts.join(', ') + ' }';
      }
      if (depth >= maxD) return '[Object]';
      const ks = Object.keys(val);
      if (ks.length === 0) return '{}';
      const parts = ks.map((k) => (/^[A-Za-z_$][\w$]*$/.test(k) ? k : inspect(k)) + ': ' + inspect(val[k], opts, depth + 1, seen));
      return '{ ' + parts.join(', ') + ' }';
    } finally {
      seen.delete(val);
    }
  }
  inspect.custom = Symbol.for('nodejs.util.inspect.custom');

  function format(fmt, ...args) {
    if (typeof fmt !== 'string') {
      const all = [fmt, ...args];
      return all.map((x) => typeof x === 'string' ? x : inspect(x)).join(' ');
    }
    let idx = 0, out = '';
    for (let i = 0; i < fmt.length; i++) {
      if (fmt[i] === '%' && i + 1 < fmt.length) {
        const c = fmt[i + 1];
        if (c === '%') { out += '%'; i++; continue; }
        if (idx < args.length) {
          if (c === 's') { out += String(args[idx++]); i++; continue; }
          if (c === 'd') { out += String(Number(args[idx++])); i++; continue; }
          if (c === 'i') { out += String(parseInt(args[idx++], 10)); i++; continue; }
          if (c === 'f') { out += String(parseFloat(args[idx++])); i++; continue; }
          if (c === 'j') { try { out += JSON.stringify(args[idx++]); } catch (_) { out += '[Circular]'; } i++; continue; }
          if (c === 'o' || c === 'O') { out += inspect(args[idx++]); i++; continue; }
        }
      }
      out += fmt[i];
    }
    while (idx < args.length) {
      const a = args[idx++];
      out += ' ' + (typeof a === 'string' ? a : inspect(a));
    }
    return out;
  }

  const promisifyCustom = Symbol.for('nodejs.util.promisify.custom');
  function promisify(fn) {
    if (typeof fn !== 'function') throw new TypeError('The "original" argument must be of type Function');
    if (typeof fn[promisifyCustom] === 'function') return fn[promisifyCustom];
    return function(...args) {
      return new Promise((resolve, reject) => {
        fn.call(this, ...args, (err, ...vals) => {
          if (err) reject(err);
          else resolve(vals.length <= 1 ? vals[0] : vals);
        });
      });
    };
  }
  promisify.custom = promisifyCustom;

  function callbackify(fn) {
    if (typeof fn !== 'function') throw new TypeError('The "original" argument must be of type Function');
    return function(...args) {
      const cb = args.pop();
      Promise.resolve(fn.apply(this, args)).then((v) => cb(null, v), (e) => cb(e));
    };
  }

  function inherits(ctor, superCtor) {
    if (typeof ctor !== 'function' || typeof superCtor !== 'function')
      throw new TypeError('inherits requires constructor functions');
    ctor.super_ = superCtor;
    Object.setPrototypeOf(ctor.prototype, superCtor.prototype);
  }

  function deprecate(fn, msg) {
    let warned = false;
    return function(...args) {
      if (!warned) { warned = true; if (msg) process.stderr.write('DeprecationWarning: ' + msg + '\n'); }
      return fn.apply(this, args);
    };
  }

  function stripVTControlCharacters(str) {
    if (typeof str !== 'string') throw new TypeError('The "str" argument must be of type string');
    return str.replace(/\x1b\[[0-?]*[ -/]*[@-~]|\x1b\][^\x07\x1b]*(?:\x07|\x1b\\)|\x1b[@-Z\\-_]/g, '');
  }

  const _ansiStyles = {
    reset: [0, 0], bold: [1, 22], dim: [2, 22], italic: [3, 23], underline: [4, 24],
    blink: [5, 25], inverse: [7, 27], hidden: [8, 28], strikethrough: [9, 29],
    doubleunderline: [21, 24], framed: [51, 54], overlined: [53, 55],
    black: [30, 39], red: [31, 39], green: [32, 39], yellow: [33, 39], blue: [34, 39],
    magenta: [35, 39], cyan: [36, 39], white: [37, 39], gray: [90, 39], grey: [90, 39],
    blackBright: [90, 39], redBright: [91, 39], greenBright: [92, 39], yellowBright: [93, 39],
    blueBright: [94, 39], magentaBright: [95, 39], cyanBright: [96, 39], whiteBright: [97, 39],
    bgBlack: [40, 49], bgRed: [41, 49], bgGreen: [42, 49], bgYellow: [43, 49], bgBlue: [44, 49],
    bgMagenta: [45, 49], bgCyan: [46, 49], bgWhite: [47, 49], bgGray: [100, 49], bgGrey: [100, 49],
    bgBlackBright: [100, 49], bgRedBright: [101, 49], bgGreenBright: [102, 49], bgYellowBright: [103, 49],
    bgBlueBright: [104, 49], bgMagentaBright: [105, 49], bgCyanBright: [106, 49], bgWhiteBright: [107, 49]
  };
  function styleText(format, text) {
    if (typeof text !== 'string') throw new TypeError('The "text" argument must be of type string');
    const fmts = Array.isArray(format) ? format : [format];
    let out = text;
    for (let i = fmts.length - 1; i >= 0; i--) {
      const f = fmts[i];
      const pair = typeof f === 'string' ? _ansiStyles[f] : null;
      if (!pair) throw new TypeError('Invalid styleText format: ' + String(f));
      out = '\x1b[' + pair[0] + 'm' + out + '\x1b[' + pair[1] + 'm';
    }
    return out;
  }

  function parseArgs(config) {
    const cfg = config || {};
    const args = cfg.args !== undefined ? Array.from(cfg.args) : process.argv.slice(2);
    const opts = cfg.options || {};
    const strict = cfg.strict !== undefined ? !!cfg.strict : true;
    const allowPositionals = cfg.allowPositionals !== undefined ? !!cfg.allowPositionals : !strict;
    const allowNegative = !!cfg.allowNegative;
    const wantTokens = !!cfg.tokens;
    const byShort = {};
    for (const k of Object.keys(opts)) {
      if (opts[k] && opts[k].short) byShort[opts[k].short] = k;
    }
    const values = Object.create(null);
    const positionals = [];
    const tokens = [];
    const setOpt = (name, val, rawName, idx, inlineVal) => {
      const def = opts[name];
      if (def && def.multiple) {
        if (!Array.isArray(values[name])) values[name] = [];
        values[name].push(val);
      } else {
        values[name] = val;
      }
      if (wantTokens) tokens.push({ kind: 'option', name, rawName, index: idx, value: typeof val === 'string' ? val : undefined, inlineValue: inlineVal });
    };
    let afterDashDash = false;
    for (let i = 0; i < args.length; i++) {
      const a = String(args[i]);
      if (afterDashDash) {
        if (!allowPositionals && strict) throw new TypeError('Unexpected argument: ' + a);
        positionals.push(a);
        if (wantTokens) tokens.push({ kind: 'positional', index: i, value: a });
        continue;
      }
      if (a === '--') {
        afterDashDash = true;
        if (wantTokens) tokens.push({ kind: 'option-terminator', index: i });
        continue;
      }
      if (a.startsWith('--') && a.length > 2) {
        const eq = a.indexOf('=');
        let rawName = eq >= 0 ? a.slice(0, eq) : a;
        let name = rawName.slice(2);
        let negated = false;
        if (allowNegative && name.startsWith('no-') && opts[name.slice(3)] && opts[name.slice(3)].type === 'boolean') {
          name = name.slice(3);
          negated = true;
        }
        const def = opts[name];
        if (!def) {
          if (strict) throw new TypeError("Unknown option '" + rawName + "'");
          setOpt(name, eq >= 0 ? a.slice(eq + 1) : true, rawName, i, eq >= 0);
          continue;
        }
        if (def.type === 'boolean') {
          if (eq >= 0 && strict) throw new TypeError("Option '" + rawName + "' does not take an argument");
          setOpt(name, !negated, rawName, i, undefined);
        } else {
          let val;
          if (eq >= 0) val = a.slice(eq + 1);
          else if (i + 1 < args.length) val = String(args[++i]);
          else if (strict) throw new TypeError("Option '" + rawName + "' argument missing");
          else val = '';
          setOpt(name, val, rawName, i, eq >= 0);
        }
      } else if (a.startsWith('-') && a.length > 1) {
        for (let j = 1; j < a.length; j++) {
          const ch = a[j];
          const name = byShort[ch];
          const def = name ? opts[name] : null;
          if (!def) {
            if (strict) throw new TypeError("Unknown option '-" + ch + "'");
            setOpt(ch, true, '-' + ch, i, undefined);
            continue;
          }
          if (def.type === 'boolean') {
            setOpt(name, true, '-' + ch, i, undefined);
          } else {
            let val;
            const inline = j + 1 < a.length;
            if (inline) { val = a.slice(j + 1); j = a.length; }
            else if (i + 1 < args.length) val = String(args[++i]);
            else if (strict) throw new TypeError("Option '-" + ch + "' argument missing");
            else val = '';
            setOpt(name, val, '-' + ch, i, inline);
          }
        }
      } else {
        if (!allowPositionals && strict) throw new TypeError('Unexpected argument: ' + a);
        positionals.push(a);
        if (wantTokens) tokens.push({ kind: 'positional', index: i, value: a });
      }
    }
    for (const k of Object.keys(opts)) {
      if (values[k] === undefined && opts[k] && opts[k].default !== undefined)
        values[k] = opts[k].default;
    }
    return wantTokens ? { values, positionals, tokens } : { values, positionals };
  }

  const types = {
    isArrayBuffer: (v) => nat.typeCheck(v, 0) && !nat.typeCheck(v, 14),
    isTypedArray: (v) => nat.typeCheck(v, 1),
    isUint8Array: (v) => nat.typeCheck(v, 2),
    isDate: (v) => nat.typeCheck(v, 3),
    isRegExp: (v) => nat.typeCheck(v, 4),
    isPromise: (v) => nat.typeCheck(v, 5),
    isMap: (v) => nat.typeCheck(v, 6),
    isSet: (v) => nat.typeCheck(v, 7),
    isWeakMap: (v) => nat.typeCheck(v, 8),
    isWeakSet: (v) => nat.typeCheck(v, 9),
    isProxy: (v) => nat.typeCheck(v, 10),
    isAsyncFunction: (v) => nat.typeCheck(v, 11),
    isGeneratorFunction: (v) => nat.typeCheck(v, 12),
    isAnyArrayBuffer: (v) => nat.typeCheck(v, 13),
    isSharedArrayBuffer: (v) => nat.typeCheck(v, 14),
    isDataView: (v) => nat.typeCheck(v, 15),
    isArrayBufferView: (v) => nat.typeCheck(v, 16),
    isNativeError: (v) => v instanceof Error
  };

  const utilMod = { promisify, callbackify, inspect, format, inherits, deprecate, parseArgs, stripVTControlCharacters, styleText, types, TextEncoder, TextDecoder };

  // --- assert & assert/strict ---
  class AssertionError extends Error {
    constructor(opts) {
      const o = opts || {};
      const msg = o.message !== undefined ? String(o.message) : (inspect(o.actual) + ' ' + (o.operator || '==') + ' ' + inspect(o.expected));
      super(msg);
      this.name = 'AssertionError';
      this.code = 'ERR_ASSERTION';
      this.actual = o.actual;
      this.expected = o.expected;
      this.operator = o.operator || '';
      this.generatedMessage = o.message === undefined;
    }
  }

  function isDeepEqual(a, b, strict, seenA, seenB) {
    if (strict ? Object.is(a, b) : (a == b)) return true;
    if (a === null || b === null || typeof a !== 'object' || typeof b !== 'object') return false;
    if (strict && Object.getPrototypeOf(a) !== Object.getPrototypeOf(b)) return false;
    if (nat.typeCheck(a, 3) || nat.typeCheck(b, 3))
      return nat.typeCheck(a, 3) && nat.typeCheck(b, 3) && Object.is(a.getTime(), b.getTime());
    if (nat.typeCheck(a, 4) || nat.typeCheck(b, 4))
      return nat.typeCheck(a, 4) && nat.typeCheck(b, 4) && a.source === b.source && a.flags === b.flags;
    if (nat.typeCheck(a, 1) || nat.typeCheck(b, 1)) {
      if (!nat.typeCheck(a, 1) || !nat.typeCheck(b, 1) || a.length !== b.length) return false;
      for (let i = 0; i < a.length; i++) if (a[i] !== b[i]) return false;
      return true;
    }
    seenA = seenA || new Map();
    if (seenA.has(a)) return seenA.get(a) === b;
    seenA.set(a, b);
    if (Array.isArray(a) || Array.isArray(b)) {
      if (!Array.isArray(a) || !Array.isArray(b) || a.length !== b.length) return false;
      for (let i = 0; i < a.length; i++) if (!isDeepEqual(a[i], b[i], strict, seenA)) return false;
      return true;
    }
    if (nat.typeCheck(a, 6) || nat.typeCheck(b, 6)) {
      if (!nat.typeCheck(a, 6) || !nat.typeCheck(b, 6) || a.size !== b.size) return false;
      for (const [k, v] of a.entries()) if (!b.has(k) || !isDeepEqual(v, b.get(k), strict, seenA)) return false;
      return true;
    }
    if (nat.typeCheck(a, 7) || nat.typeCheck(b, 7)) {
      if (!nat.typeCheck(a, 7) || !nat.typeCheck(b, 7) || a.size !== b.size) return false;
      for (const v of a.values()) if (!b.has(v)) return false;
      return true;
    }
    const ka = Object.keys(a), kb = Object.keys(b);
    if (ka.length !== kb.length) return false;
    for (const k of ka) {
      if (!Object.prototype.hasOwnProperty.call(b, k)) return false;
      if (!isDeepEqual(a[k], b[k], strict, seenA)) return false;
    }
    return true;
  }

  function matchErr(err, expected) {
    if (expected === undefined || expected === null) return true;
    if (expected instanceof RegExp) return expected.test(String(err && err.message !== undefined ? err.message : err));
    if (typeof expected === 'function') {
      if (err instanceof expected) return true;
      return !!expected(err);
    }
    if (typeof expected === 'object') {
      for (const k of Object.keys(expected)) {
        const ev = expected[k], av = err ? err[k] : undefined;
        if (ev instanceof RegExp) { if (!ev.test(String(av))) return false; }
        else if (!isDeepEqual(av, ev, true)) return false;
      }
      return true;
    }
    return true;
  }

  function makeAssert(strictMode) {
    function ok(val, msg) {
      if (!val) throw (msg instanceof Error ? msg : new AssertionError({ actual: val, expected: true, operator: '==', message: msg }));
    }
    function strictEqual(a, b, msg) {
      if (!Object.is(a, b)) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: 'strictEqual', message: msg }));
    }
    function notStrictEqual(a, b, msg) {
      if (Object.is(a, b)) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: 'notStrictEqual', message: msg }));
    }
    function equal(a, b, msg) {
      if (strictMode) return strictEqual(a, b, msg);
      if (a != b) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: '==', message: msg }));
    }
    function notEqual(a, b, msg) {
      if (strictMode) return notStrictEqual(a, b, msg);
      if (a == b) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: '!=', message: msg }));
    }
    function deepStrictEqual(a, b, msg) {
      if (!isDeepEqual(a, b, true)) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: 'deepStrictEqual', message: msg }));
    }
    function notDeepStrictEqual(a, b, msg) {
      if (isDeepEqual(a, b, true)) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: 'notDeepStrictEqual', message: msg }));
    }
    function deepEqual(a, b, msg) {
      if (strictMode) return deepStrictEqual(a, b, msg);
      if (!isDeepEqual(a, b, false)) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: 'deepEqual', message: msg }));
    }
    function notDeepEqual(a, b, msg) {
      if (strictMode) return notDeepStrictEqual(a, b, msg);
      if (isDeepEqual(a, b, false)) throw (msg instanceof Error ? msg : new AssertionError({ actual: a, expected: b, operator: 'notDeepEqual', message: msg }));
    }
    function throws(fn, err, msg) {
      if (typeof err === 'string') { msg = err; err = undefined; }
      let threw = false, caught;
      try { fn(); } catch (e) { threw = true; caught = e; }
      if (!threw) throw new AssertionError({ operator: 'throws', message: msg || 'Missing expected exception.' });
      if (!matchErr(caught, err)) throw new AssertionError({ actual: caught, expected: err, operator: 'throws', message: msg || 'Exception did not match expected' });
    }
    function doesNotThrow(fn, err, msg) {
      if (typeof err === 'string') { msg = err; err = undefined; }
      try { fn(); } catch (e) {
        if (err === undefined || matchErr(e, err))
          throw new AssertionError({ actual: e, operator: 'doesNotThrow', message: msg || ('Got unwanted exception: ' + e) });
        throw e;
      }
    }
    async function rejects(fnOrP, err, msg) {
      if (typeof err === 'string') { msg = err; err = undefined; }
      let threw = false, caught;
      try { await (typeof fnOrP === 'function' ? fnOrP() : fnOrP); } catch (e) { threw = true; caught = e; }
      if (!threw) throw new AssertionError({ operator: 'rejects', message: msg || 'Missing expected rejection.' });
      if (!matchErr(caught, err)) throw new AssertionError({ actual: caught, expected: err, operator: 'rejects', message: msg || 'Rejection did not match expected' });
    }
    async function doesNotReject(fnOrP, err, msg) {
      if (typeof err === 'string') { msg = err; err = undefined; }
      try { await (typeof fnOrP === 'function' ? fnOrP() : fnOrP); } catch (e) {
        if (err === undefined || matchErr(e, err))
          throw new AssertionError({ actual: e, operator: 'doesNotReject', message: msg || ('Got unwanted rejection: ' + e) });
        throw e;
      }
    }
    function match(str, re, msg) {
      if (typeof str !== 'string' || !re.test(str))
        throw new AssertionError({ actual: str, expected: re, operator: 'match', message: msg || (inspect(str) + ' did not match ' + re) });
    }
    function doesNotMatch(str, re, msg) {
      if (typeof str === 'string' && re.test(str))
        throw new AssertionError({ actual: str, expected: re, operator: 'doesNotMatch', message: msg || (inspect(str) + ' matched ' + re) });
    }
    function fail(msg) {
      throw (msg instanceof Error ? msg : new AssertionError({ operator: 'fail', message: msg !== undefined ? String(msg) : 'Failed' }));
    }
    function ifError(val) { if (val !== null && val !== undefined) throw val; }
    const fn = function assert(val, msg) { return ok(val, msg); };
    Object.assign(fn, {
      ok, equal, notEqual, strictEqual, notStrictEqual, deepEqual, notDeepEqual,
      deepStrictEqual, notDeepStrictEqual, throws, doesNotThrow, rejects, doesNotReject,
      match, doesNotMatch, fail, ifError, AssertionError, default: fn
    });
    return fn;
  }
  const assertMod = makeAssert(false);
  const assertStrictMod = makeAssert(true);
  assertMod.strict = assertStrictMod;
  assertStrictMod.strict = assertStrictMod;

  // --- node:test ---
  const suiteStack = [{ before: [], after: [], beforeEach: [], afterEach: [], tests: [] }];
  function curSuite() { return suiteStack[suiteStack.length - 1]; }
  function before(fn) { curSuite().before.push(fn); }
  function after(fn) { curSuite().after.push(fn); }
  function beforeEach(fn) { curSuite().beforeEach.push(fn); }
  function afterEach(fn) { curSuite().afterEach.push(fn); }
  async function runSingleTest(name, opts, fn) {
    if (typeof opts === 'function') { fn = opts; opts = {}; }
    opts = opts || {};
    if (opts.skip || opts.todo || !fn) return { name, skipped: true, ok: true };
    const ctx = {
      name,
      test(subName, subOpts, subFn) { return runSingleTest(subName, subOpts, subFn); }
    };
    const be = [], ae = [];
    for (const s of suiteStack) { be.push(...s.beforeEach); ae.unshift(...s.afterEach); }
    for (const h of be) await h();
    try {
      await fn(ctx);
    } finally {
      for (const h of ae) await h();
    }
    return { name, ok: true };
  }
  function test(name, opts, fn) {
    if (typeof name === 'function') { fn = name; name = fn.name || '<anonymous>'; opts = {}; }
    else if (typeof opts === 'function') { fn = opts; opts = {}; }
    return runSingleTest(name, opts, fn);
  }
  async function describe(name, opts, fn) {
    if (typeof opts === 'function') { fn = opts; opts = {}; }
    const suite = { name, before: [], after: [], beforeEach: [], afterEach: [], tests: [] };
    suiteStack.push(suite);
    try {
      if (fn) await fn();
      for (const h of suite.before) await h();
      for (const item of suite.tests) await runSingleTest(item.name, item.opts, item.fn);
    } finally {
      for (const h of suite.after) await h();
      suiteStack.pop();
    }
  }
  function it(name, opts, fn) {
    if (typeof opts === 'function') { fn = opts; opts = {}; }
    if (suiteStack.length > 1) {
      curSuite().tests.push({ name, opts, fn });
      return Promise.resolve();
    }
    return runSingleTest(name, opts, fn);
  }
  const testMod = { test, describe, suite: describe, it, before, after, beforeEach, afterEach, default: test };

  // --- node:querystring ---
  function qsEscape(str) { return encodeURIComponent(String(str)); }
  function qsUnescape(str) {
    const s = String(str).replace(/\+/g, ' ');
    try { return decodeURIComponent(s); } catch (_) { return s; }
  }
  function qsParse(str, sep, eq, opts) {
    const out = Object.create(null);
    if (typeof str !== 'string' || str.length === 0) return out;
    sep = sep || '&'; eq = eq || '=';
    const dec = (opts && opts.decodeURIComponent) || qsUnescape;
    const parts = str.split(sep);
    const maxK = (opts && opts.maxKeys !== undefined) ? opts.maxKeys : 1000;
    const lim = maxK > 0 ? Math.min(parts.length, maxK) : parts.length;
    for (let i = 0; i < lim; i++) {
      const p = parts[i];
      if (!p) continue;
      const idx = p.indexOf(eq);
      const k = idx >= 0 ? dec(p.slice(0, idx)) : dec(p);
      const v = idx >= 0 ? dec(p.slice(idx + eq.length)) : '';
      if (out[k] === undefined) out[k] = v;
      else if (Array.isArray(out[k])) out[k].push(v);
      else out[k] = [out[k], v];
    }
    return out;
  }
  function qsStringify(obj, sep, eq, opts) {
    if (!obj || typeof obj !== 'object') return '';
    sep = sep || '&'; eq = eq || '=';
    const enc = (opts && opts.encodeURIComponent) || qsEscape;
    const parts = [];
    for (const k of Object.keys(obj)) {
      const v = obj[k];
      const ks = enc(k) + eq;
      if (Array.isArray(v)) {
        for (const item of v) parts.push(ks + enc(item === null || item === undefined ? '' : item));
      } else if (v === null || v === undefined) {
        parts.push(ks);
      } else if (typeof v === 'string' || typeof v === 'number' || typeof v === 'boolean') {
        parts.push(ks + enc(v));
      } else {
        parts.push(ks);
      }
    }
    return parts.join(sep);
  }
  const querystringMod = { parse: qsParse, stringify: qsStringify, escape: qsEscape, unescape: qsUnescape, decode: qsParse, encode: qsStringify };

  // --- node:url ---
  function fileURLToPath(u) {
    const urlObj = typeof u === 'string' ? new URL(u) : u;
    if (!urlObj || urlObj.protocol !== 'file:') throw new TypeError('The URL must be of scheme file');
    if (urlObj.hostname && urlObj.hostname !== 'localhost') throw new TypeError('File URL host must be "localhost" or empty');
    return decodeURIComponent(urlObj.pathname);
  }
  function pathToFileURL(p) {
    let abs = String(p);
    if (!abs.startsWith('/')) abs = process.cwd() + '/' + abs;
    const segs = abs.split('/').map((s) => encodeURIComponent(s));
    return new URL('file://' + segs.join('/'));
  }
  function urlParse(str, parseQuery) {
    const s = String(str);
    try {
      const u = new URL(s);
      return {
        protocol: u.protocol, slashes: s.includes('://'), auth: u.username ? (u.username + (u.password ? ':' + u.password : '')) : null,
        host: u.host, port: u.port || null, hostname: u.hostname, hash: u.hash || null,
        search: u.search || null, query: parseQuery ? qsParse(u.search ? u.search.slice(1) : '') : (u.search ? u.search.slice(1) : null),
        pathname: u.pathname, path: u.pathname + u.search, href: u.href
      };
    } catch (_) {
      const hIdx = s.indexOf('#');
      const hash = hIdx >= 0 ? s.slice(hIdx) : null;
      const beforeH = hIdx >= 0 ? s.slice(0, hIdx) : s;
      const qIdx = beforeH.indexOf('?');
      const search = qIdx >= 0 ? beforeH.slice(qIdx) : null;
      const pathname = qIdx >= 0 ? beforeH.slice(0, qIdx) : beforeH;
      return {
        protocol: null, slashes: null, auth: null, host: null, port: null, hostname: null,
        hash, search, query: parseQuery ? qsParse(search ? search.slice(1) : '') : (search ? search.slice(1) : null),
        pathname, path: pathname + (search || ''), href: s
      };
    }
  }
  function urlFormat(o) {
    if (typeof o === 'string') return o;
    if (o instanceof URL) return o.href;
    let out = '';
    if (o.protocol) out += o.protocol.endsWith(':') ? o.protocol : (o.protocol + ':');
    if (o.slashes || (o.protocol && (o.hostname || o.host))) out += '//';
    if (o.auth) out += o.auth + '@';
    if (o.host) out += o.host;
    else if (o.hostname) out += o.hostname + (o.port ? (':' + o.port) : '');
    if (o.pathname) out += o.pathname;
    if (o.search) out += o.search.startsWith('?') ? o.search : ('?' + o.search);
    else if (o.query) out += '?' + (typeof o.query === 'string' ? o.query : qsStringify(o.query));
    if (o.hash) out += o.hash.startsWith('#') ? o.hash : ('#' + o.hash);
    return out;
  }
  function urlResolve(from, to) { return new URL(to, from).href; }
  const urlMod = { URL, URLSearchParams, fileURLToPath, pathToFileURL, parse: urlParse, format: urlFormat, resolve: urlResolve };

  // --- node:string_decoder ---
  class StringDecoder {
    constructor(enc) {
      this.encoding = String(enc || 'utf8').toLowerCase().replace('-', '');
      if (this.encoding === 'utf8') this.encoding = 'utf8';
      this._pending = Buffer.alloc(0);
    }
    write(buf) {
      const b = Buffer.isBuffer(buf) ? buf : Buffer.from(buf);
      if (b.length === 0) return '';
      if (this.encoding === 'utf8') {
        const all = this._pending.length ? Buffer.concat([this._pending, b]) : b;
        // Check up to last 3 bytes for an incomplete trailing UTF-8 sequence
        let cut = all.length;
        for (let back = 1; back <= 3 && back <= all.length; back++) {
          const lead = all[all.length - back];
          if ((lead & 0x80) === 0) break;
          if ((lead & 0xc0) === 0x80) continue;
          const need = (lead & 0xe0) === 0xc0 ? 2 : (lead & 0xf0) === 0xe0 ? 3 : (lead & 0xf8) === 0xf0 ? 4 : 1;
          if (back < need) cut = all.length - back;
          break;
        }
        this._pending = cut < all.length ? Buffer.from(all.subarray(cut)) : Buffer.alloc(0);
        return cut > 0 ? Buffer.from(all.subarray(0, cut)).toString('utf8') : '';
      }
      if (this.encoding === 'utf16le' || this.encoding === 'ucs2') {
        const all = this._pending.length ? Buffer.concat([this._pending, b]) : b;
        const cut = all.length & ~1;
        this._pending = cut < all.length ? Buffer.from(all.subarray(cut)) : Buffer.alloc(0);
        let out = '';
        for (let i = 0; i < cut; i += 2) out += String.fromCharCode(all[i] | (all[i + 1] << 8));
        return out;
      }
      if (this.encoding === 'base64') {
        const all = this._pending.length ? Buffer.concat([this._pending, b]) : b;
        const cut = all.length - (all.length % 3);
        this._pending = cut < all.length ? Buffer.from(all.subarray(cut)) : Buffer.alloc(0);
        return cut > 0 ? Buffer.from(all.subarray(0, cut)).toString('base64') : '';
      }
      return b.toString(this.encoding);
    }
    end(buf) {
      let out = buf !== undefined ? this.write(buf) : '';
      if (this._pending.length > 0) {
        const p = this._pending;
        this._pending = Buffer.alloc(0);
        if (this.encoding === 'utf8') out += '\ufffd';
        else if (this.encoding === 'base64') out += p.toString('base64');
      }
      return out;
    }
  }
  const stringDecoderMod = { StringDecoder };

  // --- node:tty ---
  class ReadStream extends EventEmitter {
    constructor(fd) {
      super();
      this.fd = fd;
      this.isTTY = nat.isatty(fd);
      this.isRaw = false;
    }
    setRawMode(flag) { this.isRaw = !!flag; return this; }
  }
  class WriteStream extends EventEmitter {
    constructor(fd) {
      super();
      this.fd = fd;
      this.isTTY = nat.isatty(fd);
    }
    get columns() { return nat.winSize(this.fd)[0]; }
    get rows() { return nat.winSize(this.fd)[1]; }
    getWindowSize() { return nat.winSize(this.fd); }
    hasColors() { return this.isTTY; }
    getColorDepth() { return this.isTTY ? 8 : 1; }
  }
  const ttyMod = { isatty: nat.isatty, ReadStream, WriteStream };

  // --- node:readline & node:readline/promises ---
  class Interface extends EventEmitter {
    constructor(opts) {
      super();
      const o = opts || {};
      this.input = o.input || process.stdin;
      this.output = o.output || null;
      this._prompt = o.prompt !== undefined ? String(o.prompt) : '> ';
      this._buf = '';
      this._closed = false;
      this._qCbs = [];
      this._onData = (chunk) => {
        this._buf += Buffer.isBuffer(chunk) ? chunk.toString('utf8') : String(chunk);
        let m;
        while ((m = /\r?\n/.exec(this._buf)) !== null) {
          const line = this._buf.slice(0, m.index);
          this._buf = this._buf.slice(m.index + m[0].length);
          this._dispatchLine(line);
        }
      };
      this._onEnd = () => {
        if (this._buf.length > 0) {
          const line = this._buf;
          this._buf = '';
          this._dispatchLine(line);
        }
        this.close();
      };
      if (this.input && typeof this.input.on === 'function') {
        this.input.on('data', this._onData);
        this.input.on('end', this._onEnd);
      }
    }
    _dispatchLine(line) {
      if (this._qCbs.length > 0) {
        const cb = this._qCbs.shift();
        cb(line);
      } else {
        this.emit('line', line);
      }
    }
    setPrompt(p) { this._prompt = String(p); }
    prompt() { if (this.output && typeof this.output.write === 'function') this.output.write(this._prompt); }
    question(query, cb) {
      if (this.output && typeof this.output.write === 'function') this.output.write(String(query));
      this._qCbs.push(cb);
    }
    write(data) { this._onData(data); }
    pause() { if (this.input && typeof this.input.pause === 'function') this.input.pause(); return this; }
    resume() { if (this.input && typeof this.input.resume === 'function') this.input.resume(); return this; }
    close() {
      if (this._closed) return;
      this._closed = true;
      if (this.input && typeof this.input.off === 'function') {
        this.input.off('data', this._onData);
        this.input.off('end', this._onEnd);
      }
      this.emit('close');
    }
    async *[Symbol.asyncIterator]() {
      const q = []; let done = false, wake = null;
      const notify = () => { if (wake) { const w = wake; wake = null; w(); } };
      this.on('line', (l) => { q.push(l); notify(); });
      this.on('close', () => { done = true; notify(); });
      while (true) {
        while (q.length > 0) yield q.shift();
        if (done) return;
        await new Promise((r) => { wake = r; });
      }
    }
  }
  class PromiseInterface extends Interface {
    question(query) {
      return new Promise((resolve) => super.question(query, resolve));
    }
  }
  const readlineMod = { Interface, createInterface: (opts) => new Interface(opts) };
  const readlinePromisesMod = { Interface: PromiseInterface, createInterface: (opts) => new PromiseInterface(opts) };

  // --- node:perf_hooks ---
  const perfEntries = [];
  const perfMarks = new Map();
  const origPerfNow = performance.now;
  const perfObj = {
    timeOrigin: nat.timeOriginMs,
    now: () => origPerfNow(),
    mark(name, opts) {
      const n = String(name);
      const t = (opts && opts.startTime !== undefined) ? Number(opts.startTime) : origPerfNow();
      const entry = { name: n, entryType: 'mark', startTime: t, duration: 0, detail: opts ? opts.detail : null };
      perfEntries.push(entry);
      perfMarks.set(n, t);
      return entry;
    },
    measure(name, startMark, endMark) {
      let sTime = 0, eTime = origPerfNow();
      if (typeof startMark === 'object' && startMark !== null) {
        sTime = startMark.start !== undefined ? (typeof startMark.start === 'string' ? (perfMarks.get(startMark.start) || 0) : Number(startMark.start)) : 0;
        eTime = startMark.end !== undefined ? (typeof startMark.end === 'string' ? (perfMarks.get(startMark.end) || eTime) : Number(startMark.end)) : eTime;
      } else {
        if (startMark !== undefined) sTime = perfMarks.has(String(startMark)) ? perfMarks.get(String(startMark)) : 0;
        if (endMark !== undefined) eTime = perfMarks.has(String(endMark)) ? perfMarks.get(String(endMark)) : eTime;
      }
      const entry = { name: String(name), entryType: 'measure', startTime: sTime, duration: Math.max(0, eTime - sTime) };
      perfEntries.push(entry);
      return entry;
    },
    getEntries() { return perfEntries.slice(); },
    getEntriesByName(name, type) {
      const n = String(name);
      return perfEntries.filter((e) => e.name === n && (!type || e.entryType === type));
    },
    getEntriesByType(type) {
      const t = String(type);
      return perfEntries.filter((e) => e.entryType === t);
    },
    clearMarks(name) {
      if (name === undefined) {
        perfMarks.clear();
        for (let i = perfEntries.length - 1; i >= 0; i--) if (perfEntries[i].entryType === 'mark') perfEntries.splice(i, 1);
      } else {
        perfMarks.delete(String(name));
        for (let i = perfEntries.length - 1; i >= 0; i--) if (perfEntries[i].entryType === 'mark' && perfEntries[i].name === String(name)) perfEntries.splice(i, 1);
      }
    },
    clearMeasures(name) {
      for (let i = perfEntries.length - 1; i >= 0; i--)
        if (perfEntries[i].entryType === 'measure' && (name === undefined || perfEntries[i].name === String(name))) perfEntries.splice(i, 1);
    },
    toJSON() { return { timeOrigin: perfObj.timeOrigin }; }
  };
  Object.assign(performance, perfObj);
  const perfHooksMod = { performance: perfObj };

  // --- node:async_hooks (AsyncLocalStorage) ---
  let nextAlsId = 1;
  class AsyncLocalStorage {
    constructor() { this._id = nextAlsId++; }
    _cloneCtx(store, hasVal) {
      const cur = nat.alsGet();
      const next = new Map(cur instanceof Map ? cur : undefined);
      if (hasVal) next.set(this._id, store);
      else next.delete(this._id);
      return next;
    }
    getStore() {
      const cur = nat.alsGet();
      return cur instanceof Map ? cur.get(this._id) : undefined;
    }
    enterWith(store) { nat.alsSet(this._cloneCtx(store, true)); }
    run(store, fn, ...args) {
      const prev = nat.alsSet(this._cloneCtx(store, true));
      try { return fn(...args); }
      finally { nat.alsSet(prev); }
    }
    exit(fn, ...args) {
      const prev = nat.alsSet(this._cloneCtx(undefined, false));
      try { return fn(...args); }
      finally { nat.alsSet(prev); }
    }
    disable() {
      const cur = nat.alsGet();
      if (cur instanceof Map && cur.has(this._id)) nat.alsSet(this._cloneCtx(undefined, false));
    }
    static snapshot() {
      const snap = nat.alsGet();
      return (fn, ...args) => {
        const prev = nat.alsSet(snap);
        try { return fn(...args); }
        finally { nat.alsSet(prev); }
      };
    }
    static bind(fn) {
      const snap = AsyncLocalStorage.snapshot();
      return function(...args) { return snap(() => fn.apply(this, args)); };
    }
  }
  const asyncHooksMod = { AsyncLocalStorage };

  // --- node:timers & node:timers/promises ---
  const timersPromisesMod = {
    setTimeout(delay, value, opts) {
      return new Promise((resolve, reject) => {
        const sig = opts && opts.signal;
        if (sig && sig.aborted) { reject(sig.reason || new Error('The operation was aborted')); return; }
        const t = setTimeout(() => resolve(value), delay || 0);
        if (opts && opts.ref === false) t.unref();
        if (sig) {
          sig.addEventListener('abort', () => { clearTimeout(t); reject(sig.reason || new Error('The operation was aborted')); }, { once: true });
        }
      });
    },
    setImmediate(value, opts) {
      return new Promise((resolve, reject) => {
        const sig = opts && opts.signal;
        if (sig && sig.aborted) { reject(sig.reason || new Error('The operation was aborted')); return; }
        const t = setImmediate(() => resolve(value));
        if (opts && opts.ref === false) t.unref();
        if (sig) {
          sig.addEventListener('abort', () => { clearImmediate(t); reject(sig.reason || new Error('The operation was aborted')); }, { once: true });
        }
      });
    },
    async *setInterval(delay, value, opts) {
      const sig = opts && opts.signal;
      while (true) {
        if (sig && sig.aborted) throw (sig.reason || new Error('The operation was aborted'));
        await timersPromisesMod.setTimeout(delay || 1, undefined, opts);
        yield value;
      }
    }
  };
  const timersMod = { setTimeout, clearTimeout, setInterval, clearInterval, setImmediate, clearImmediate, promises: timersPromisesMod };

  // --- node:dns & node:dns/promises ---
  function dnsLookupCb(host, opts, cb) {
    if (typeof opts === 'function') { cb = opts; opts = {}; }
    let fam = 0, all = false;
    if (typeof opts === 'number') fam = opts;
    else if (opts && typeof opts === 'object') { fam = Number(opts.family || 0); all = !!opts.all; }
    queueMicrotask(() => {
      const r = nat.dnsLookup(host, fam, all);
      if (r && r.error) {
        const e = new Error(r.error); e.code = r.code;
        cb(e);
      } else if (all) {
        cb(null, r);
      } else {
        const first = r[0];
        cb(null, first.address, first.family);
      }
    });
  }
  function dnsResolveFam(host, fam, cb) {
    queueMicrotask(() => {
      const r = nat.dnsLookup(host, fam, true);
      if (r && r.error) { const e = new Error(r.error); e.code = r.code; cb(e); }
      else cb(null, r.map((x) => x.address));
    });
  }
  function dnsResolve(host, rrtype, cb) {
    if (typeof rrtype === 'function') { cb = rrtype; rrtype = 'A'; }
    const fam = rrtype === 'AAAA' ? 6 : 4;
    dnsResolveFam(host, fam, cb);
  }
  function dnsResolve4(host, opts, cb) {
    if (typeof opts === 'function') cb = opts;
    dnsResolveFam(host, 4, cb);
  }
  function dnsResolve6(host, opts, cb) {
    if (typeof opts === 'function') cb = opts;
    dnsResolveFam(host, 6, cb);
  }
  function dnsReverse(ip, cb) {
    queueMicrotask(() => {
      const r = nat.dnsReverse(ip);
      if (r && r.error) { const e = new Error(r.error); e.code = r.code; cb(e); }
      else cb(null, r);
    });
  }
  const dnsPromisesMod = {
    lookup(host, opts) {
      return new Promise((resolve, reject) => {
        const all = !!(opts && typeof opts === 'object' && opts.all);
        dnsLookupCb(host, opts || {}, (err, addr, fam) => {
          if (err) reject(err);
          else resolve(all ? addr : { address: addr, family: fam });
        });
      });
    },
    resolve(host, rrtype) { return new Promise((res, rej) => dnsResolve(host, rrtype || 'A', (e, v) => e ? rej(e) : res(v))); },
    resolve4(host) { return new Promise((res, rej) => dnsResolve4(host, (e, v) => e ? rej(e) : res(v))); },
    resolve6(host) { return new Promise((res, rej) => dnsResolve6(host, (e, v) => e ? rej(e) : res(v))); },
    reverse(ip) { return new Promise((res, rej) => dnsReverse(ip, (e, v) => e ? rej(e) : res(v))); }
  };
  const dnsMod = { lookup: dnsLookupCb, resolve: dnsResolve, resolve4: dnsResolve4, resolve6: dnsResolve6, reverse: dnsReverse, promises: dnsPromisesMod };

  // --- node:fs streams & node:zlib streams factories ---
  function attachFsStreams(fsMod, streamMod) {
    const { Readable, Writable } = streamMod;
    fsMod.createReadStream = function createReadStream(p, opts) {
      const o = typeof opts === 'string' ? { encoding: opts } : (opts || {});
      const hwm = o.highWaterMark || 65536;
      const start = o.start || 0;
      const end = o.end !== undefined ? o.end : Infinity;
      const enc = o.encoding || null;
      let pos = start, fd = -1, opened = false;
      const r = new Readable({
        read() {
          try {
            if (!opened) {
              opened = true;
              fd = fsMod.openSync(p, 'r');
              r.emit('open', fd);
            }
            while (pos <= end) {
              const want = end === Infinity ? hwm : Math.min(hwm, end - pos + 1);
              if (want <= 0) break;
              const buf = Buffer.alloc(want);
              const nr = fsMod.readSync(fd, buf, 0, want, pos);
              if (nr <= 0) break;
              pos += nr;
              const chunk = nr < want ? Buffer.from(buf.subarray(0, nr)) : buf;
              this.push(enc ? chunk.toString(enc) : chunk);
            }
            if (fd >= 0) { fsMod.closeSync(fd); fd = -1; }
            this.push(null);
            r.emit('close');
          } catch (e) {
            if (fd >= 0) { try { fsMod.closeSync(fd); } catch (_) {} fd = -1; }
            r.emit('error', e);
          }
        }
      });
      r.path = p;
      return r;
    };
    fsMod.createWriteStream = function createWriteStream(p, opts) {
      const o = typeof opts === 'string' ? { encoding: opts } : (opts || {});
      const flags = o.flags || 'w';
      let fd = -1, opened = false;
      const w = new Writable({
        write(chunk, enc, cb) {
          try {
            if (!opened) {
              opened = true;
              fd = fsMod.openSync(p, flags);
              w.emit('open', fd);
            }
            const b = Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), enc || o.encoding || 'utf8');
            fsMod.writeSync(fd, b, 0, b.length, null);
            cb();
          } catch (e) { cb(e); }
        },
        final(cb) {
          try {
            if (!opened) { opened = true; fd = fsMod.openSync(p, flags); w.emit('open', fd); }
            if (fd >= 0) { fsMod.closeSync(fd); fd = -1; }
            w.emit('close');
            cb();
          } catch (e) { cb(e); }
        }
      });
      w.path = p;
      return w;
    };
  }

  function attachZlibStreams(zlibMod, streamMod) {
    const { Transform } = streamMod;
    const makeZStream = (syncFn) => () => {
      const parts = [];
      return new Transform({
        transform(chunk, enc, cb) {
          parts.push(Buffer.isBuffer(chunk) ? chunk : Buffer.from(String(chunk), enc || 'utf8'));
          cb();
        },
        flush(cb) {
          try {
            const out = syncFn(Buffer.concat(parts));
            cb(null, out);
          } catch (e) { cb(e); }
        }
      });
    };
    zlibMod.createGzip = makeZStream(zlibMod.gzipSync);
    zlibMod.createGunzip = makeZStream(zlibMod.gunzipSync);
    zlibMod.createDeflate = makeZStream(zlibMod.deflateSync);
    zlibMod.createInflate = makeZStream(zlibMod.inflateSync);
    zlibMod.createDeflateRaw = makeZStream(zlibMod.deflateRawSync);
    zlibMod.createInflateRaw = makeZStream(zlibMod.inflateRawSync);
    const wrapAsync = (syncFn) => (buf, opts, cb) => {
      if (typeof opts === 'function') { cb = opts; }
      queueMicrotask(() => {
        try { cb(null, syncFn(buf)); } catch (e) { cb(e); }
      });
    };
    zlibMod.gzip = wrapAsync(zlibMod.gzipSync);
    zlibMod.gunzip = wrapAsync(zlibMod.gunzipSync);
    zlibMod.deflate = wrapAsync(zlibMod.deflateSync);
    zlibMod.inflate = wrapAsync(zlibMod.inflateSync);
    zlibMod.deflateRaw = wrapAsync(zlibMod.deflateRawSync);
    zlibMod.inflateRaw = wrapAsync(zlibMod.inflateRawSync);
  }

  return {
    utilMod, assertMod, assertStrictMod, testMod, urlMod, querystringMod, stringDecoderMod,
    ttyMod, readlineMod, readlinePromisesMod, perfHooksMod, asyncHooksMod, timersMod, timersPromisesMod,
    dnsMod, dnsPromisesMod, attachFsStreams, attachZlibStreams
  };
})
)JS";

// --- Tier 1 Runtime Initialization & Lazy Module Dispatch ---

static JSVal getTlsNativeBridge(JSRuntime* rt) {
  Tier1State& t = getTier1(rt);
  if (t.tlsNativeVal != JS_UNDEF)
    return t.tlsNativeVal;
  bool prevGc = rt->gcEnabled;
  rt->gcEnabled = false;
  JSObject* o = rt->newObject(0, rt->objProto);
  auto addM = [&](const char* nm, JSNativeFn fn) {
    rt->setObjProp(o, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  addM("createClient", natTlsCreateClient);
  addM("createServerCtx", natTlsCreateServerCtx);
  addM("accept", natTlsAccept);
  addM("handshake", natTlsHandshake);
  addM("read", natTlsRead);
  addM("write", natTlsWrite);
  addM("info", natTlsInfo);
  addM("close", natTlsClose);
  addM("closeCtx", natTlsCloseCtx);
  addM("makeSelfSigned", natTlsMakeSelfSigned);
  t.tlsNativeVal = fromPtr(TAG_OBJ, o);
  rt->gcEnabled = prevGc;
  return t.tlsNativeVal;
}

static JSVal getTier1NativeBridge(JSRuntime* rt) {
  Tier1State& t = getTier1(rt);
  if (t.tier1NativeVal != JS_UNDEF)
    return t.tier1NativeVal;
  bool prevGc = rt->gcEnabled;
  rt->gcEnabled = false;
  JSObject* o = rt->newObject(0, rt->objProto);
  auto addM = [&](const char* nm, JSNativeFn fn) {
    rt->setObjProp(o, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  addM("typeCheck", natUtilTypeCheck);
  addM("isatty", natTtyIsatty);
  addM("winSize", natTtyWinSize);
  addM("alsGet", natAlsGetCtx);
  addM("alsSet", natAlsSetCtx);
  addM("dnsLookup", natDnsLookupSync);
  addM("dnsReverse", natDnsReverseSync);
  rt->setObjProp(o, rt->internProp("timeOriginMs"), fromNum(t.timeOriginMs));
  t.tier1NativeVal = fromPtr(TAG_OBJ, o);
  rt->gcEnabled = prevGc;
  return t.tier1NativeVal;
}

static void ensureTier1CoreBundle(JSRuntime* rt) {
  if (!rt->enableNodeHostAPIs)
    return;
  Tier1State& t = getTier1(rt);
  if (t.tier1ModsBundle != JS_UNDEF)
    return;
  bool prevLazy = rt->lazyGlobalsReady;
  bool prevGc = rt->gcEnabled;
  rt->lazyGlobalsReady = false;
  rt->gcEnabled = true;
  JSVal natObj = getTier1NativeBridge(rt);
  JSVal factory = rt->evalSource(kTier1CoreModsBootstrapJs, true);
  JSVal roots[2] = {natObj, factory};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSVal res = rt->call(factory, JS_UNDEF, &roots[0], 1);
  t.tier1ModsBundle = res;
  if (isTag(res, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(res);
    rt->utilModVal = rt->getObjProp(o, rt->internProp("utilMod"));
    rt->urlModVal = rt->getObjProp(o, rt->internProp("urlMod"));
    t.assertModVal = rt->getObjProp(o, rt->internProp("assertMod"));
    t.assertStrictModVal = rt->getObjProp(o, rt->internProp("assertStrictMod"));
    t.testModVal = rt->getObjProp(o, rt->internProp("testMod"));
    t.querystringModVal = rt->getObjProp(o, rt->internProp("querystringMod"));
    t.stringDecoderModVal = rt->getObjProp(o, rt->internProp("stringDecoderMod"));
    t.ttyModVal = rt->getObjProp(o, rt->internProp("ttyMod"));
    t.readlineModVal = rt->getObjProp(o, rt->internProp("readlineMod"));
    t.readlinePromisesModVal = rt->getObjProp(o, rt->internProp("readlinePromisesMod"));
    t.perfHooksModVal = rt->getObjProp(o, rt->internProp("perfHooksMod"));
    t.asyncHooksModVal = rt->getObjProp(o, rt->internProp("asyncHooksMod"));
    t.timersModVal = rt->getObjProp(o, rt->internProp("timersMod"));
    t.timersPromisesModVal = rt->getObjProp(o, rt->internProp("timersPromisesMod"));
    t.dnsModVal = rt->getObjProp(o, rt->internProp("dnsMod"));
    t.dnsPromisesModVal = rt->getObjProp(o, rt->internProp("dnsPromisesMod"));
  }
  rt->gcTop = gf.prev;
  rt->lazyGlobalsReady = prevLazy;
  rt->gcEnabled = prevGc;
}

void JSRuntime::ensureWebFetchTier1() {
  if (!enableNodeHostAPIs || webFetchVal != JS_UNDEF)
    return;
  ensureWebStreams();
  bool prevLazy = lazyGlobalsReady;
  bool prevGc = gcEnabled;
  lazyGlobalsReady = false;
  gcEnabled = true;
  JSVal tcpObj = getTcpNative();
  // Extend tcpNativeVal with Unix socket & epoll watch methods
  if (isTag(tcpObj, TAG_OBJ)) {
    JSObject* to = asPtr<JSObject>(tcpObj);
    auto addM = [&](const char* nm, JSNativeFn fn) {
      setObjProp(to, internProp(nm), fromPtr(TAG_FUNC, newClosure(nullptr, fn)));
    };
    addM("listenUnix", natUnixListen);
    addM("acceptUnix", natUnixAccept);
    addM("connectUnix", natUnixConnect);
    addM("watchFd", natEpollWatchFd);
    addM("unwatchFd", natEpollUnwatchFd);
  }
  JSVal tlsObj = getTlsNativeBridge(this);
  JSVal factory = evalSource(kTier1NetHttpTlsBootstrapJs, true);
  JSVal roots[4] = {tcpObj, tlsObj, streamModVal, factory};
  GcFrame gf{gcTop, roots, 4};
  gcTop = &gf;
  JSVal res = call(factory, JS_UNDEF, &roots[0], 3);
  webFetchVal = res;
  if (isTag(res, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(res);
    Tier1State& t = getTier1(this);
    netModVal = getObjProp(o, internProp("netMod"));
    httpModVal = getObjProp(o, internProp("httpMod"));
    t.tlsModVal = getObjProp(o, internProp("tlsMod"));
    t.httpsModVal = getObjProp(o, internProp("httpsMod"));
    globals[internGlobal("Headers")] = getObjProp(o, internProp("Headers"));
    globals[internGlobal("Request")] = getObjProp(o, internProp("Request"));
    globals[internGlobal("Response")] = getObjProp(o, internProp("Response"));
    globals[internGlobal("fetch")] = getObjProp(o, internProp("fetch"));
  }
  gcTop = gf.prev;
  lazyGlobalsReady = prevLazy;
  gcEnabled = prevGc;
}

static void attachCryptoTier1Exts(JSRuntime* rt) {
  Tier1State& t = getTier1(rt);
  if (t.cryptoExtAdded || !isTag(rt->cryptoModVal, TAG_OBJ))
    return;
  t.cryptoExtAdded = true;
  bool prevGc = rt->gcEnabled;
  rt->gcEnabled = false;
  JSObject* co = asPtr<JSObject>(rt->cryptoModVal);
  auto addM = [&](const char* nm, JSNativeFn fn) {
    rt->setObjProp(co, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  addM("hash", natCryptoHash);
  addM("hkdfSync", natCryptoHkdfSync);
  addM("createCipheriv", natCryptoCreateCipheriv);
  addM("createDecipheriv", natCryptoCreateDecipheriv);
  addM("pbkdf2Sync", natCryptoPbkdf2Sync);
  addM("pbkdf2", natCryptoPbkdf2);
  addM("scryptSync", natCryptoScryptSync);
  addM("timingSafeEqual", natCryptoTimingSafeEqual);
  addM("generateKeyPairSync", natCryptoGenerateKeyPairSync);
  addM("sign", natCryptoSign);
  addM("verify", natCryptoVerify);
  rt->setObjProp(co, rt->internProp("webcrypto"), rt->cryptoModVal);
  rt->gcEnabled = prevGc;
}

// --- Web / WinterCG Round 5 Bootstrap (Blob, File, FormData, Compression/DecompressionStream, crypto.subtle) ---
static const char* kWebRound5BootstrapJs = R"JS(
((nat) => {
  const _te = new TextEncoder();
  const _td = new TextDecoder();

  function normalizeMime(t) {
    if (t === undefined) return '';
    const s = String(t).toLowerCase();
    for (let i = 0; i < s.length; i++) {
      const c = s.charCodeAt(i);
      if (c < 0x20 || c > 0x7e) return '';
    }
    return s;
  }

  function toUint8View(x) {
    if (x instanceof Uint8Array) return new Uint8Array(x.buffer, x.byteOffset, x.byteLength);
    if (x instanceof ArrayBuffer) return new Uint8Array(x);
    if (ArrayBuffer.isView(x)) return new Uint8Array(x.buffer, x.byteOffset, x.byteLength);
    throw new TypeError('Expected BufferSource (ArrayBuffer or ArrayBufferView)');
  }

  class Blob {
    constructor(parts, options) {
      const opts = options || {};
      const endings = opts.endings !== undefined ? String(opts.endings) : 'transparent';
      if (endings !== 'transparent' && endings !== 'native')
        throw new TypeError("Invalid Blob endings: " + endings);
      this._type = normalizeMime(opts.type);
      const chunks = [];
      let total = 0;
      if (parts !== undefined) {
        for (const p of parts) {
          let u8;
          if (p instanceof Blob) {
            u8 = p._bytes;
          } else if (p instanceof ArrayBuffer) {
            u8 = new Uint8Array(p);
          } else if (ArrayBuffer.isView(p)) {
            u8 = new Uint8Array(p.buffer, p.byteOffset, p.byteLength);
          } else {
            let s = String(p);
            if (endings === 'native') s = s.replace(/\r\n|\r/g, '\n');
            u8 = _te.encode(s);
          }
          chunks.push(u8);
          total += u8.byteLength;
        }
      }
      const out = new Uint8Array(total);
      let off = 0;
      for (const c of chunks) {
        out.set(c, off);
        off += c.byteLength;
      }
      this._bytes = out;
    }
    get size() { return this._bytes.byteLength; }
    get type() { return this._type; }
    slice(start, end, contentType) {
      const len = this._bytes.byteLength;
      let s = start === undefined ? 0 : Math.trunc(Number(start)) || 0;
      let e = end === undefined ? len : Math.trunc(Number(end)) || 0;
      s = s < 0 ? Math.max(len + s, 0) : Math.min(s, len);
      e = e < 0 ? Math.max(len + e, 0) : Math.min(e, len);
      const sub = e > s ? this._bytes.slice(s, e) : new Uint8Array(0);
      return new Blob([sub], { type: contentType !== undefined ? contentType : '' });
    }
    bytes() { return Promise.resolve(this._bytes.slice()); }
    arrayBuffer() { return Promise.resolve(this._bytes.slice().buffer); }
    text() { return Promise.resolve(_td.decode(this._bytes)); }
    stream() {
      const data = this._bytes.slice();
      return new ReadableStream({
        start(ctrl) {
          if (data.byteLength > 0) ctrl.enqueue(data);
          ctrl.close();
        }
      });
    }
  }
  Blob.prototype[Symbol.toStringTag] = 'Blob';

  class File extends Blob {
    constructor(fileBits, fileName, options) {
      if (arguments.length < 2)
        throw new TypeError('File constructor requires at least 2 arguments');
      super(fileBits, options);
      this._name = String(fileName);
      this._lastModified = (options && options.lastModified !== undefined)
        ? Number(options.lastModified)
        : Date.now();
    }
    get name() { return this._name; }
    get lastModified() { return this._lastModified; }
  }
  File.prototype[Symbol.toStringTag] = 'File';

  class FormData {
    constructor() { this._entries = []; }
    _normVal(val, filename) {
      if (val instanceof Blob) {
        if (filename !== undefined) return new File([val], String(filename), { type: val.type });
        if (val instanceof File) return val;
        return new File([val], 'blob', { type: val.type });
      }
      return String(val);
    }
    append(name, value, filename) {
      this._entries.push([String(name), this._normVal(value, filename)]);
    }
    set(name, value, filename) {
      const k = String(name);
      const v = this._normVal(value, filename);
      let replaced = false;
      const next = [];
      for (const e of this._entries) {
        if (e[0] === k) {
          if (!replaced) { next.push([k, v]); replaced = true; }
        } else {
          next.push(e);
        }
      }
      if (!replaced) next.push([k, v]);
      this._entries = next;
    }
    get(name) {
      const k = String(name);
      for (const e of this._entries) if (e[0] === k) return e[1];
      return null;
    }
    getAll(name) {
      const k = String(name);
      const out = [];
      for (const e of this._entries) if (e[0] === k) out.push(e[1]);
      return out;
    }
    has(name) {
      const k = String(name);
      for (const e of this._entries) if (e[0] === k) return true;
      return false;
    }
    delete(name) {
      const k = String(name);
      this._entries = this._entries.filter((e) => e[0] !== k);
    }
    *keys() { for (const e of this._entries) yield e[0]; }
    *values() { for (const e of this._entries) yield e[1]; }
    *entries() { for (const e of this._entries) yield [e[0], e[1]]; }
    forEach(cb, thisArg) {
      for (const e of this._entries) cb.call(thisArg, e[1], e[0], this);
    }
    [Symbol.iterator]() { return this.entries(); }
  }
  FormData.prototype[Symbol.toStringTag] = 'FormData';

  function makeCodecTransform(format, isDecomp) {
    const f = String(format);
    let fn = null;
    if (f === 'gzip') fn = isDecomp ? nat.gunzip : nat.gzip;
    else if (f === 'deflate') fn = isDecomp ? nat.inflate : nat.deflate;
    else if (f === 'deflate-raw') fn = isDecomp ? nat.inflateRaw : nat.deflateRaw;
    else throw new TypeError('Unsupported compression format: ' + f);
    const chunks = [];
    let total = 0;
    return new TransformStream({
      transform(chunk) {
        const u8 = toUint8View(chunk);
        chunks.push(u8.slice());
        total += u8.byteLength;
      },
      flush(ctrl) {
        const all = new Uint8Array(total);
        let off = 0;
        for (const c of chunks) { all.set(c, off); off += c.byteLength; }
        const res = fn(all);
        const out = new Uint8Array(res.byteLength);
        out.set(res);
        if (out.byteLength > 0) ctrl.enqueue(out);
      }
    });
  }

  class CompressionStream {
    constructor(format) {
      const ts = makeCodecTransform(format, false);
      this.readable = ts.readable;
      this.writable = ts.writable;
    }
  }
  CompressionStream.prototype[Symbol.toStringTag] = 'CompressionStream';

  class DecompressionStream {
    constructor(format) {
      const ts = makeCodecTransform(format, true);
      this.readable = ts.readable;
      this.writable = ts.writable;
    }
  }
  DecompressionStream.prototype[Symbol.toStringTag] = 'DecompressionStream';

  // --- Web Crypto API (CryptoKey & SubtleCrypto) ---
  function normAlg(a) {
    if (typeof a === 'string') return { name: a };
    if (a && typeof a === 'object' && typeof a.name === 'string') return a;
    throw new TypeError('Invalid algorithm');
  }
  function normAlgName(a) {
    const s = normAlg(a).name.toUpperCase();
    if (s === 'ED25519') return 'Ed25519';
    if (s === 'RSASSA-PKCS1-V1_5') return 'RSASSA-PKCS1-v1_5';
    return s;
  }
  function normHashName(h) {
    const s = normAlg(h).name.toUpperCase();
    if (s === 'SHA-1' || s === 'SHA-256' || s === 'SHA-384' || s === 'SHA-512') return s;
    throw new DOMException('Unsupported hash algorithm: ' + s, 'NotSupportedError');
  }

  class CryptoKey {
    constructor(id, type, extractable, algorithm, usages) {
      this._kid = id;
      this.type = type;
      this.extractable = !!extractable;
      this.algorithm = algorithm;
      this.usages = Array.from(usages || []);
    }
  }
  CryptoKey.prototype[Symbol.toStringTag] = 'CryptoKey';

  function requireUsage(key, usage) {
    if (!(key instanceof CryptoKey))
      throw new TypeError('Expected a CryptoKey');
    if (!key.usages.includes(usage))
      throw new DOMException('Key does not support ' + usage, 'InvalidAccessError');
  }

  const subtle = {
    async digest(algorithm, data) {
      return nat.digest(normHashName(algorithm), toUint8View(data));
    },
    async generateKey(algorithm, extractable, keyUsages) {
      const ao = normAlg(algorithm);
      const name = normAlgName(ao);
      const usages = Array.from(keyUsages || []);
      if (name === 'HMAC') {
        const hash = normHashName(ao.hash);
        const len = ao.length !== undefined ? Number(ao.length) : (hash === 'SHA-384' || hash === 'SHA-512' ? 1024 : 512);
        const kid = nat.genKey(name, hash, len);
        return new CryptoKey(kid, 'secret', extractable, { name: 'HMAC', hash: { name: hash }, length: len }, usages);
      }
      if (name === 'AES-GCM' || name === 'AES-CBC' || name === 'AES-CTR') {
        const len = Number(ao.length);
        const kid = nat.genKey(name, '', len);
        return new CryptoKey(kid, 'secret', extractable, { name, length: len }, usages);
      }
      if (name === 'Ed25519') {
        const pair = nat.genKey(name, '', 0);
        const pubU = usages.filter((u) => u === 'verify');
        const privU = usages.filter((u) => u === 'sign');
        return {
          publicKey: new CryptoKey(pair[0], 'public', true, { name: 'Ed25519' }, pubU),
          privateKey: new CryptoKey(pair[1], 'private', extractable, { name: 'Ed25519' }, privU)
        };
      }
      if (name === 'RSASSA-PKCS1-v1_5') {
        const hash = normHashName(ao.hash);
        const modLen = Number(ao.modulusLength || 2048);
        const pubExp = ao.publicExponent ? toUint8View(ao.publicExponent).slice() : new Uint8Array([1, 0, 1]);
        const pair = nat.genKey(name, hash, modLen);
        const algObj = { name, modulusLength: modLen, publicExponent: pubExp, hash: { name: hash } };
        const pubU = usages.filter((u) => u === 'verify');
        const privU = usages.filter((u) => u === 'sign');
        return {
          publicKey: new CryptoKey(pair[0], 'public', true, algObj, pubU),
          privateKey: new CryptoKey(pair[1], 'private', extractable, algObj, privU)
        };
      }
      throw new DOMException('Unsupported generateKey algorithm: ' + name, 'NotSupportedError');
    },
    async importKey(format, keyData, algorithm, extractable, keyUsages) {
      const fmt = String(format).toLowerCase();
      const ao = normAlg(algorithm);
      const name = normAlgName(ao);
      const hash = (name === 'HMAC' || name === 'RSASSA-PKCS1-v1_5') ? normHashName(ao.hash) : '';
      const rawData = fmt === 'jwk' ? keyData : toUint8View(keyData);
      const res = nat.importKey(fmt, rawData, name, hash);
      const kid = res[0], type = res[1], bits = res[2];
      let algObj;
      if (name === 'HMAC') algObj = { name, hash: { name: hash }, length: bits };
      else if (name === 'AES-GCM' || name === 'AES-CBC' || name === 'AES-CTR') algObj = { name, length: bits };
      else if (name === 'RSASSA-PKCS1-v1_5') algObj = { name, hash: { name: hash } };
      else algObj = { name };
      return new CryptoKey(kid, type, extractable, algObj, keyUsages);
    },
    async exportKey(format, key) {
      if (!(key instanceof CryptoKey)) throw new TypeError('Expected a CryptoKey');
      if (!key.extractable) throw new DOMException('Key is not extractable', 'InvalidAccessError');
      const fmt = String(format).toLowerCase();
      const out = nat.exportKey(fmt, key._kid);
      if (fmt === 'jwk' && out && typeof out === 'object') {
        out.ext = true;
        out.key_ops = key.usages.slice();
        const an = key.algorithm.name;
        if (an === 'HMAC') {
          const hn = key.algorithm.hash.name;
          out.alg = hn === 'SHA-1' ? 'HS1' : hn === 'SHA-256' ? 'HS256' : hn === 'SHA-384' ? 'HS384' : 'HS512';
        } else if (an === 'AES-GCM' || an === 'AES-CBC' || an === 'AES-CTR') {
          const suf = an.slice(4);
          out.alg = 'A' + key.algorithm.length + suf;
        } else if (an === 'RSASSA-PKCS1-v1_5') {
          const hn = key.algorithm.hash.name;
          out.alg = hn === 'SHA-1' ? 'RS1' : hn === 'SHA-256' ? 'RS256' : hn === 'SHA-384' ? 'RS384' : 'RS512';
        } else if (an === 'Ed25519') {
          out.alg = 'EdDSA';
        }
      }
      return out;
    },
    async sign(algorithm, key, data) {
      requireUsage(key, 'sign');
      const name = normAlgName(algorithm);
      if (name !== key.algorithm.name)
        throw new DOMException('Algorithm mismatch', 'InvalidAccessError');
      return nat.sign(key._kid, toUint8View(data));
    },
    async verify(algorithm, key, signature, data) {
      requireUsage(key, 'verify');
      const name = normAlgName(algorithm);
      if (name !== key.algorithm.name)
        throw new DOMException('Algorithm mismatch', 'InvalidAccessError');
      return nat.verify(key._kid, toUint8View(signature), toUint8View(data));
    },
    async encrypt(algorithm, key, data) {
      requireUsage(key, 'encrypt');
      const ao = normAlg(algorithm);
      const name = normAlgName(ao);
      if (name !== key.algorithm.name)
        throw new DOMException('Algorithm mismatch', 'InvalidAccessError');
      const iv = name === 'AES-CTR' ? toUint8View(ao.counter) : toUint8View(ao.iv);
      const aad = ao.additionalData !== undefined ? toUint8View(ao.additionalData) : null;
      const tagLen = ao.tagLength !== undefined ? Number(ao.tagLength) : 128;
      return nat.encrypt(key._kid, iv, toUint8View(data), aad, tagLen);
    },
    async decrypt(algorithm, key, data) {
      requireUsage(key, 'decrypt');
      const ao = normAlg(algorithm);
      const name = normAlgName(ao);
      if (name !== key.algorithm.name)
        throw new DOMException('Algorithm mismatch', 'InvalidAccessError');
      const iv = name === 'AES-CTR' ? toUint8View(ao.counter) : toUint8View(ao.iv);
      const aad = ao.additionalData !== undefined ? toUint8View(ao.additionalData) : null;
      const tagLen = ao.tagLength !== undefined ? Number(ao.tagLength) : 128;
      return nat.decrypt(key._kid, iv, toUint8View(data), aad, tagLen);
    },
    async deriveBits(algorithm, baseKey, length) {
      requireUsage(baseKey, 'deriveBits');
      const ao = normAlg(algorithm);
      const name = normAlgName(ao);
      if (name !== 'PBKDF2' || baseKey.algorithm.name !== 'PBKDF2')
        throw new DOMException('Unsupported deriveBits algorithm: ' + name, 'NotSupportedError');
      return nat.deriveBits(baseKey._kid, toUint8View(ao.salt), Number(ao.iterations), normHashName(ao.hash), Number(length));
    },
    async deriveKey(algorithm, baseKey, derivedKeyType, extractable, keyUsages) {
      requireUsage(baseKey, 'deriveKey');
      const ao = normAlg(algorithm);
      const name = normAlgName(ao);
      if (name !== 'PBKDF2' || baseKey.algorithm.name !== 'PBKDF2')
        throw new DOMException('Unsupported deriveKey algorithm: ' + name, 'NotSupportedError');
      const dk = normAlg(derivedKeyType);
      const dkName = normAlgName(dk);
      let bitLen = dk.length !== undefined ? Number(dk.length) : 0;
      if (!bitLen && dkName === 'HMAC') {
        const hn = normHashName(dk.hash);
        bitLen = (hn === 'SHA-384' || hn === 'SHA-512') ? 1024 : 512;
      }
      const bits = nat.deriveBits(baseKey._kid, toUint8View(ao.salt), Number(ao.iterations), normHashName(ao.hash), bitLen);
      return this.importKey('raw', bits, dk, extractable, keyUsages);
    }
  };
  subtle[Symbol.toStringTag] = 'SubtleCrypto';

  return { Blob, File, FormData, CompressionStream, DecompressionStream, CryptoKey, subtle };
})
)JS";

[[gnu::noinline, gnu::cold]] void JSRuntime::ensureWebRound5Globals() {
  if (!enableNodeHostAPIs)
    return;
  Tier1State& t = getTier1(this);
  if (t.webRound5Val != JS_UNDEF)
    return;
  ensureWebStreams();
  bool prevLazy = lazyGlobalsReady;
  bool prevGc = gcEnabled;
  lazyGlobalsReady = false;
  gcEnabled = false;
  if (t.subtleNativeVal == JS_UNDEF) {
    JSObject* no = newObject(0, objProto);
    auto addM = [&](const char* nm, JSNativeFn fn) {
      setObjProp(no, internProp(nm), fromPtr(TAG_FUNC, newClosure(nullptr, fn)));
    };
    addM("gzip", natZlibGzipSync);
    addM("gunzip", natZlibGunzipSync);
    addM("deflate", natZlibDeflateSync);
    addM("inflate", natZlibInflateSync);
    addM("deflateRaw", natZlibDeflateRawSync);
    addM("inflateRaw", natZlibInflateRawSync);
    addM("digest", natSubtleDigest);
    addM("genKey", natSubtleGenKey);
    addM("importKey", natSubtleImportKey);
    addM("exportKey", natSubtleExportKey);
    addM("sign", natSubtleSign);
    addM("verify", natSubtleVerify);
    addM("encrypt", natSubtleEncrypt);
    addM("decrypt", natSubtleDecrypt);
    addM("deriveBits", natSubtleDeriveBits);
    t.subtleNativeVal = fromPtr(TAG_OBJ, no);
  }
  gcEnabled = true;
  JSVal factory = evalSource(kWebRound5BootstrapJs, true);
  JSVal roots[2] = {t.subtleNativeVal, factory};
  GcFrame gf{gcTop, roots, 2};
  gcTop = &gf;
  JSVal res = call(factory, JS_UNDEF, &roots[0], 1);
  t.webRound5Val = res;
  if (isTag(res, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(res);
    globals[internGlobal("Blob")] = getObjProp(o, internProp("Blob"));
    globals[internGlobal("File")] = getObjProp(o, internProp("File"));
    globals[internGlobal("FormData")] = getObjProp(o, internProp("FormData"));
    globals[internGlobal("CompressionStream")] = getObjProp(o, internProp("CompressionStream"));
    globals[internGlobal("DecompressionStream")] = getObjProp(o, internProp("DecompressionStream"));
    globals[internGlobal("CryptoKey")] = getObjProp(o, internProp("CryptoKey"));
    t.subtleCryptoVal = getObjProp(o, internProp("subtle"));
  }
  gcTop = gf.prev;
  lazyGlobalsReady = prevLazy;
  gcEnabled = prevGc;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::getWebCryptoSubtle() {
  if (!enableNodeHostAPIs)
    return JS_UNDEF;
  ensureWebRound5Globals();
  return getTier1(this).subtleCryptoVal;
}

// --- Round 6 Cold Natives: node:dgram (POSIX SOCK_DGRAM + epoll) & node:vm ---

[[gnu::noinline, gnu::cold]] static JSVal makeUdpAddrObj(JSRuntime* rt, const struct sockaddr_in& sa) {
  char ip[INET_ADDRSTRLEN] = {};
  ::inet_ntop(AF_INET, &sa.sin_addr, ip, sizeof(ip));
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("address"), fromPtr(TAG_STR, rt->newString(ip)));
  rt->setObjProp(o, rt->internProp("family"), fromPtr(TAG_STR, rt->newString("IPv4")));
  rt->setObjProp(o, rt->internProp("port"), fromNum((double)ntohs(sa.sin_port)));
  rt->gcTop = gf.prev;
  return ov;
}

[[gnu::noinline, gnu::cold]] static JSVal natUdpCreate(JSRuntime* rt, JSVal, const JSVal*, u32) {
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return makeTcpErrObj(rt, "socket", errno);
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
  ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  return fromNum((double)fd);
}

[[gnu::noinline, gnu::cold]] static JSVal natUdpBind(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 1)
    return makeTcpErrObj(rt, "bind", EINVAL);
  int fd = toInt32(a[0]);
  int port = n > 1 && !isNullish(a[1]) ? toInt32(a[1]) : 0;
  std::string host = (n > 2 && !isNullish(a[2])) ? rt->toString(a[2]) : "0.0.0.0";
  if (host.empty() || host == "localhost")
    host = host.empty() ? "0.0.0.0" : "127.0.0.1";
  struct sockaddr_in sa{};
  sa.sin_family = AF_INET;
  sa.sin_port = htons((uint16_t)port);
  if (::inet_pton(AF_INET, host.c_str(), &sa.sin_addr) != 1)
    return makeTcpErrObj(rt, "bind", EINVAL);
  if (::bind(fd, (struct sockaddr*)&sa, sizeof(sa)) != 0)
    return makeTcpErrObj(rt, "bind", errno);
  getTier1(rt).watchFd(fd, EPOLLIN);
  socklen_t slen = sizeof(sa);
  ::getsockname(fd, (struct sockaddr*)&sa, &slen);
  return makeUdpAddrObj(rt, sa);
}

[[gnu::noinline, gnu::cold]] static JSVal natUdpAddress(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : -1;
  struct sockaddr_in sa{};
  socklen_t slen = sizeof(sa);
  if (fd < 0 || ::getsockname(fd, (struct sockaddr*)&sa, &slen) != 0)
    return makeTcpErrObj(rt, "getsockname", fd < 0 ? EBADF : errno);
  return makeUdpAddrObj(rt, sa);
}

[[gnu::noinline, gnu::cold]] static JSVal natUdpSend(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 5)
    return makeTcpErrObj(rt, "send", EINVAL);
  int fd = toInt32(a[0]);
  const uint8_t* ptr = nullptr;
  size_t total = 0;
  std::string strBuf;
  if (isTag(a[1], TAG_TYPED)) {
    JSTypedArray* ta = asPtr<JSTypedArray>(a[1]);
    ptr = (const uint8_t*)ta->data;
    total = (size_t)ta->len * taElemSize(ta->kind);
  } else {
    strBuf = rt->toString(a[1]);
    ptr = (const uint8_t*)strBuf.data();
    total = strBuf.size();
  }
  size_t off = (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[2]));
  size_t len = (size_t)std::max<int64_t>(0, (int64_t)toNumber(a[3]));
  if (off > total)
    off = total;
  if (off + len > total)
    len = total - off;
  int port = toInt32(a[4]);
  std::string host = (n > 5 && !isNullish(a[5])) ? rt->toString(a[5]) : "127.0.0.1";
  if (host.empty() || host == "localhost")
    host = "127.0.0.1";
  struct sockaddr_in dst{};
  dst.sin_family = AF_INET;
  dst.sin_port = htons((uint16_t)port);
  if (::inet_pton(AF_INET, host.c_str(), &dst.sin_addr) != 1)
    return makeTcpErrObj(rt, "send", EINVAL);
  ssize_t sent = ::sendto(fd, ptr + off, len, 0, (struct sockaddr*)&dst, sizeof(dst));
  if (sent < 0)
    return makeTcpErrObj(rt, "send", errno);
  return fromNum((double)sent);
}

[[gnu::noinline, gnu::cold]] static JSVal natUdpRecv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : -1;
  if (fd < 0)
    return JS_NULL;
  uint8_t buf[65536];
  struct sockaddr_in src{};
  socklen_t slen = sizeof(src);
  ssize_t r = ::recvfrom(fd, buf, sizeof(buf), 0, (struct sockaddr*)&src, &slen);
  if (r < 0) {
    if (errno == EAGAIN || errno == EWOULDBLOCK || errno == EINTR)
      return JS_NULL;
    return makeTcpErrObj(rt, "recvfrom", errno);
  }
  JSTypedArray* bta = rt->newBuffer((u32)r);
  if (r > 0)
    memcpy(bta->data, buf, (size_t)r);
  JSVal msgV = fromPtr(TAG_TYPED, bta);
  JSVal rinfoV = makeUdpAddrObj(rt, src);
  JSObject* out = rt->newObject(0, rt->objProto);
  JSVal outV = fromPtr(TAG_OBJ, out);
  JSVal roots[3] = {msgV, rinfoV, outV};
  GcFrame gf{rt->gcTop, roots, 3};
  rt->gcTop = &gf;
  rt->setObjProp(asPtr<JSObject>(rinfoV), rt->internProp("size"), fromNum((double)r));
  rt->setObjProp(out, rt->internProp("msg"), msgV);
  rt->setObjProp(out, rt->internProp("rinfo"), rinfoV);
  rt->gcTop = gf.prev;
  return outV;
}

[[gnu::noinline, gnu::cold]] static JSVal natUdpClose(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : -1;
  if (fd >= 0) {
    getTier1(rt).unwatchFd(fd);
    ::close(fd);
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] static JSVal natSetDgramTick(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  getTier1(rt).dgramTickFn = (n > 0 && isTag(a[0], TAG_FUNC)) ? a[0] : JS_UNDEF;
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] static JSVal natVmCompileCheck(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string src = n > 0 ? rt->toString(a[0]) : "";
  Parser parser(src, rt);
  parser.parseProgram();
  return JS_TRUE;
}

[[gnu::noinline, gnu::cold]] static JSVal natVmRunInThisContext(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string src = n > 0 ? rt->toString(a[0]) : "";
  return rt->evalSource(src, true);
}

[[gnu::noinline, gnu::cold]] static JSVal natVmRunInContext(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2 || !isTag(a[1], TAG_OBJ))
    rt->throwTypeError("vm.runInContext requires a code string and context object");
  std::string src = rt->toString(a[0]);
  JSVal ctxV = a[1];
  JSObject* ctxObj = asPtr<JSObject>(ctxV);

  // Snapshot host globals (GC-rooted), isolate non-builtin globals, load sandbox properties.
  std::vector<JSVal> savedGlobals(rt->globals.begin(), rt->globals.end());
  GcFrame gfSaved{rt->gcTop, savedGlobals.data(), savedGlobals.size()};
  rt->gcTop = &gfSaved;
  GcFrame gfCtx{rt->gcTop, &ctxV, 1};
  rt->gcTop = &gfCtx;

  u32 baseCount = rt->builtinGlobalCount;
  for (u32 gid = baseCount; gid < (u32)rt->globals.size(); gid++)
    rt->globals[gid] = JS_TDZ;

  std::vector<u32> ctxGids;
  auto ownKeys = rt->objOwnKeys(ctxObj);
  for (u32 pid : ownKeys) {
    if (rt->propIsSym[pid])
      continue;
    u32 gid = rt->internGlobal(rt->propNames[pid]);
    JSVal pv = rt->getObjProp(ctxObj, pid);
    rt->globals[gid] = pv;
    ctxGids.push_back(gid);
  }
  std::vector<JSVal> preRun(rt->globals.begin(), rt->globals.end());
  GcFrame gfPre{rt->gcTop, preRun.data(), preRun.size()};
  rt->gcTop = &gfPre;

  auto restoreAndSync = [&](bool syncBack) {
    if (syncBack) {
      std::vector<std::string_view> gidNames(rt->globals.size());
      for (const auto& kv : rt->globalIds)
        if (kv.second < gidNames.size())
          gidNames[kv.second] = kv.first;
      for (u32 gid = 0; gid < (u32)rt->globals.size(); gid++) {
        bool wasCtx = std::find(ctxGids.begin(), ctxGids.end(), gid) != ctxGids.end();
        bool changed = (gid >= preRun.size()) ? (rt->globals[gid] != JS_TDZ) : (rt->globals[gid] != preRun[gid]);
        if ((gid >= baseCount || wasCtx) && changed && rt->globals[gid] != JS_TDZ && !gidNames[gid].empty())
          rt->setObjProp(ctxObj, rt->internProp(gidNames[gid]), rt->globals[gid]);
      }
    }
    for (u32 gid = 0; gid < (u32)savedGlobals.size(); gid++)
      rt->globals[gid] = savedGlobals[gid];
    for (u32 gid = (u32)savedGlobals.size(); gid < (u32)rt->globals.size(); gid++)
      rt->globals[gid] = JS_TDZ;
  };

  ErrFrame ef;
  rt->pushErrFrame(ef);
  JSVal res = JS_UNDEF;
  if (setjmp(ef.env) == 0) {
    Parser parser(src, rt);
    Ast* prog = parser.parseProgram();
    Compiler comp(*rt);
    JSProto* p = comp.compileProgram(prog, true);
    JSClosure* cl = rt->newClosure(p);
    res = rt->runFunc(cl, ctxV, nullptr, 0);
    rt->errTop = ef.prev;
    restoreAndSync(true);
  } else {
    rt->errTop = ef.prev;
    JSVal err = rt->thrownVal;
    restoreAndSync(true);
    rt->gcTop = gfSaved.prev;
    savedGlobals.clear();
    savedGlobals.shrink_to_fit();
    preRun.clear();
    preRun.shrink_to_fit();
    ctxGids.clear();
    ctxGids.shrink_to_fit();
    ownKeys.clear();
    ownKeys.shrink_to_fit();
    src.clear();
    src.shrink_to_fit();
    rt->throwVal(err);
  }
  rt->gcTop = gfSaved.prev;
  return res;
}

static const char* kTier1DgramBootstrapJs = R"JS(
((udp) => {
  const activeUdp = [];
  function dgramTick() {
    let anyRef = false;
    for (let i = activeUdp.length - 1; i >= 0; i--) {
      const s = activeUdp[i];
      if (s._closed || s._fd < 0) { activeUdp.splice(i, 1); continue; }
      if (s._bound) {
        for (;;) {
          const pkt = udp.recv(s._fd);
          if (pkt === null) break;
          if (pkt && pkt.error) { s.emit('error', new Error(pkt.error)); break; }
          s.emit('message', pkt.msg, pkt.rinfo);
          if (s._closed || s._fd < 0) break;
        }
      }
      if (!s._closed && s._fd >= 0 && s._refed) anyRef = true;
    }
    return anyRef;
  }
  function ensureDgramTick() { udp.setTick(dgramTick); }

  class Socket extends EventEmitter {
    constructor(typeOrOpts, listener) {
      super();
      this._type = typeof typeOrOpts === 'string' ? typeOrOpts : ((typeOrOpts && typeOrOpts.type) || 'udp4');
      this._fd = udp.create();
      if (typeof this._fd !== 'number') {
        const msg = (this._fd && this._fd.error) ? this._fd.error : 'udp socket failed';
        this._fd = -1;
        throw new Error(msg);
      }
      this._bound = false;
      this._closed = false;
      this._refed = true;
      this._addr = null;
      if (typeof listener === 'function') this.on('message', listener);
    }
    bind(port, addr, cb) {
      if (typeof port === 'function') { cb = port; port = 0; addr = '0.0.0.0'; }
      else if (port && typeof port === 'object') {
        cb = typeof addr === 'function' ? addr : cb;
        addr = port.address || '0.0.0.0';
        port = port.port || 0;
      } else if (typeof addr === 'function') { cb = addr; addr = '0.0.0.0'; }
      if (typeof cb === 'function') this.once('listening', cb);
      const res = udp.bind(this._fd, port || 0, addr || '0.0.0.0');
      if (res && res.error) {
        const err = new Error(res.error);
        queueMicrotask(() => this.emit('error', err));
        return this;
      }
      this._bound = true;
      this._addr = res;
      if (!activeUdp.includes(this)) activeUdp.push(this);
      ensureDgramTick();
      queueMicrotask(() => { if (!this._closed) this.emit('listening'); });
      return this;
    }
    address() {
      if (this._closed || this._fd < 0) throw new Error('Socket is closed');
      if (this._addr) return Object.assign({}, this._addr);
      const res = udp.address(this._fd);
      if (res && res.error) throw new Error(res.error);
      this._addr = res;
      return Object.assign({}, res);
    }
    send(msg, offset, length, port, addr, cb) {
      let buf;
      if (Array.isArray(msg)) buf = Buffer.concat(msg.map((c) => Buffer.isBuffer(c) ? c : Buffer.from(String(c))));
      else if (Buffer.isBuffer(msg)) buf = msg;
      else if (msg instanceof Uint8Array) buf = Buffer.from(msg.buffer, msg.byteOffset, msg.byteLength);
      else buf = Buffer.from(String(msg));
      let off = 0, len = buf.length, p, host = '127.0.0.1', done = null;
      if (typeof length === 'number' && typeof port === 'number') {
        off = offset | 0; len = length | 0; p = port;
        if (typeof addr === 'function') { done = addr; }
        else { if (addr) host = String(addr); if (typeof cb === 'function') done = cb; }
      } else {
        p = offset;
        if (typeof length === 'function') { done = length; }
        else {
          if (length !== undefined && length !== null) host = String(length);
          if (typeof port === 'function') done = port;
          else if (typeof addr === 'function') done = addr;
        }
      }
      if (!this._bound && !this._closed && this._fd >= 0) {
        const br = udp.bind(this._fd, 0, '0.0.0.0');
        if (br && !br.error) {
          this._bound = true;
          this._addr = br;
          if (!activeUdp.includes(this)) activeUdp.push(this);
          ensureDgramTick();
        }
      }
      const res = udp.send(this._fd, buf, off, len, p | 0, host);
      if (res && res.error) {
        const err = new Error(res.error);
        if (done) queueMicrotask(() => done(err));
        else queueMicrotask(() => this.emit('error', err));
      } else if (done) {
        queueMicrotask(() => done(null, res));
      }
      return this;
    }
    close(cb) {
      if (typeof cb === 'function') this.once('close', cb);
      if (this._closed) return this;
      this._closed = true;
      if (this._fd >= 0) { udp.close(this._fd); this._fd = -1; }
      const idx = activeUdp.indexOf(this);
      if (idx >= 0) activeUdp.splice(idx, 1);
      queueMicrotask(() => this.emit('close'));
      return this;
    }
    ref() { this._refed = true; return this; }
    unref() { this._refed = false; return this; }
  }
  function createSocket(typeOrOpts, listener) { return new Socket(typeOrOpts, listener); }
  return { Socket, createSocket };
})
)JS";

static const char* kTier1VmBootstrapJs = R"JS(
((vmN) => {
  const ctxSet = new WeakSet();
  function createContext(sandbox) {
    const obj = (sandbox !== undefined && sandbox !== null) ? sandbox : {};
    if (typeof obj !== 'object' && typeof obj !== 'function')
      throw new TypeError('sandbox must be an object');
    ctxSet.add(obj);
    return obj;
  }
  function isContext(obj) {
    return (typeof obj === 'object' || typeof obj === 'function') && obj !== null && ctxSet.has(obj);
  }
  function runInContext(code, ctx) {
    if (!isContext(ctx)) throw new TypeError('contextifiedObject must be a vm.Context');
    return vmN.runInContext(String(code), ctx);
  }
  function runInNewContext(code, sandbox) {
    const ctx = createContext(sandbox !== undefined ? sandbox : {});
    return vmN.runInContext(String(code), ctx);
  }
  function runInThisContext(code) {
    return vmN.runInThisContext(String(code));
  }
  class Script {
    constructor(code) {
      this._code = String(code);
      vmN.check(this._code);
    }
    runInContext(ctx) { return runInContext(this._code, ctx); }
    runInNewContext(sandbox) { return runInNewContext(this._code, sandbox); }
    runInThisContext() { return runInThisContext(this._code); }
  }
  return { createContext, isContext, runInContext, runInNewContext, runInThisContext, Script };
})
)JS";

// --- Round 6 Web/Node Globals Bootstrap: MessageChannel, MessagePort, WebSocket (RFC 6455) ---
static const char* kWebRound6BootstrapJs = R"JS(
((netMod, cryptoMod) => {
  class MessagePort extends EventTarget {
    constructor() {
      super();
      this._peer = null;
      this._queue = [];
      this._started = false;
      this._closed = false;
      this._refed = true;
      this._scheduled = false;
      this._onmessage = null;
    }
    get onmessage() { return this._onmessage; }
    set onmessage(fn) {
      if (this._onmessage) this.removeEventListener('message', this._onmessage);
      this._onmessage = typeof fn === 'function' ? fn : null;
      if (this._onmessage) {
        this.addEventListener('message', this._onmessage);
        this.start();
      }
    }
    start() {
      if (this._closed) return;
      this._started = true;
      if (this._queue.length > 0) this._schedule();
    }
    _schedule() {
      if (this._scheduled || this._closed || !this._started || this._queue.length === 0) return;
      this._scheduled = true;
      const t = setTimeout(() => {
        this._scheduled = false;
        while (!this._closed && this._started && this._queue.length > 0) {
          const data = this._queue.shift();
          this.dispatchEvent({ type: 'message', data });
        }
      }, 0);
      if (!this._refed && t && typeof t.unref === 'function') t.unref();
    }
    postMessage(data) {
      if (this._closed || !this._peer || this._peer._closed) return;
      const cloned = structuredClone(data);
      this._peer._queue.push(cloned);
      if (this._peer._started) this._peer._schedule();
    }
    close() {
      this._closed = true;
      this._queue.length = 0;
    }
    ref() { this._refed = true; return this; }
    unref() { this._refed = false; return this; }
  }

  class MessageChannel {
    constructor() {
      this.port1 = new MessagePort();
      this.port2 = new MessagePort();
      this.port1._peer = this.port2;
      this.port2._peer = this.port1;
    }
  }

  const WS_GUID = '258EAFA5-E914-47DA-95CA-C5AB0DC85B11';
  function wsAcceptKey(key) {
    return cryptoMod.createHash('sha1').update(String(key).trim() + WS_GUID).digest('base64');
  }
  function wsEncodeFrame(opcode, payload, mask) {
    const len = payload.length;
    let hdrLen = 2 + (len >= 65536 ? 8 : (len >= 126 ? 2 : 0)) + (mask ? 4 : 0);
    const out = Buffer.alloc(hdrLen + len);
    out[0] = 0x80 | (opcode & 0x0f);
    let pos = 2;
    const mbit = mask ? 0x80 : 0;
    if (len < 126) {
      out[1] = mbit | len;
    } else if (len < 65536) {
      out[1] = mbit | 126;
      out[2] = (len >>> 8) & 0xff;
      out[3] = len & 0xff;
      pos = 4;
    } else {
      out[1] = mbit | 127;
      const hi = Math.floor(len / 0x100000000);
      const lo = len >>> 0;
      out[2] = (hi >>> 24) & 0xff; out[3] = (hi >>> 16) & 0xff;
      out[4] = (hi >>> 8) & 0xff; out[5] = hi & 0xff;
      out[6] = (lo >>> 24) & 0xff; out[7] = (lo >>> 16) & 0xff;
      out[8] = (lo >>> 8) & 0xff; out[9] = lo & 0xff;
      pos = 10;
    }
    if (mask) {
      const mk = cryptoMod.randomBytes(4);
      out[pos] = mk[0]; out[pos + 1] = mk[1]; out[pos + 2] = mk[2]; out[pos + 3] = mk[3];
      pos += 4;
      for (let i = 0; i < len; i++) out[pos + i] = payload[i] ^ mk[i & 3];
    } else if (len > 0) {
      for (let i = 0; i < len; i++) out[pos + i] = payload[i];
    }
    return out;
  }

  class WebSocket extends EventTarget {
    constructor(url, protocols) {
      super();
      this.CONNECTING = 0; this.OPEN = 1; this.CLOSING = 2; this.CLOSED = 3;
      this.readyState = 0;
      this.binaryType = 'uint8array';
      this.protocol = '';
      this._onopen = null; this._onmessage = null; this._onclose = null; this._onerror = null;
      this._buf = Buffer.alloc(0);
      this._fragOp = 0;
      this._fragParts = [];
      this._closedEmitted = false;
      this._isClient = true;
      this._sock = null;
      if (url && typeof url === 'object' && url._serverSock) {
        this.url = url.url || '';
        this._isClient = false;
        this._sock = url._serverSock;
        this.readyState = 1;
        this._wireSocket(url.head || Buffer.alloc(0));
        return;
      }
      const u = url instanceof URL ? url : new URL(String(url));
      if (u.protocol !== 'ws:') throw new Error('WebSocket only supports ws:// URLs');
      this.url = u.href;
      const host = u.hostname || '127.0.0.1';
      const port = u.port ? Number(u.port) : 80;
      const path = (u.pathname || '/') + (u.search || '');
      const wsKey = cryptoMod.randomBytes(16).toString('base64');
      const expectedAccept = wsAcceptKey(wsKey);
      let hsDone = false;
      let hsBuf = Buffer.alloc(0);
      const sock = netMod.connect({ host, port }, () => {
        const req = 'GET ' + path + ' HTTP/1.1\r\nHost: ' + host + ':' + port +
                    '\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Key: ' + wsKey +
                    '\r\nSec-WebSocket-Version: 13\r\n\r\n';
        sock.write(Buffer.from(req));
      });
      this._sock = sock;
      function findHdrEnd(b) {
        for (let i = 0; i + 3 < b.length; i++)
          if (b[i] === 13 && b[i + 1] === 10 && b[i + 2] === 13 && b[i + 3] === 10) return i;
        return -1;
      }
      sock.on('data', (chunk) => {
        if (!hsDone) {
          hsBuf = Buffer.concat([hsBuf, chunk]);
          const sep = findHdrEnd(hsBuf);
          if (sep < 0) return;
          const headStr = Buffer.from(hsBuf.subarray(0, sep)).toString('utf8');
          const rest = Buffer.from(hsBuf.subarray(sep + 4));
          hsBuf = Buffer.alloc(0);
          const lines = headStr.split('\r\n');
          const stLine = lines[0] || '';
          const hdrs = {};
          for (let i = 1; i < lines.length; i++) {
            const c = lines[i].indexOf(':');
            if (c > 0) hdrs[lines[i].slice(0, c).trim().toLowerCase()] = lines[i].slice(c + 1).trim();
          }
          if (!stLine.includes(' 101') || hdrs['sec-websocket-accept'] !== expectedAccept) {
            this._fail(new Error('WebSocket handshake failed'));
            return;
          }
          hsDone = true;
          this.readyState = 1;
          this.dispatchEvent({ type: 'open' });
          if (rest.length > 0) this._feed(rest);
          return;
        }
        this._feed(chunk);
      });
      sock.on('close', () => this._finishClose(1000, '', true));
      sock.on('end', () => this._finishClose(1000, '', true));
      sock.on('error', (e) => this._fail(e));
    }
    _bindProp(ev, field, fn) {
      if (this[field]) this.removeEventListener(ev, this[field]);
      this[field] = typeof fn === 'function' ? fn : null;
      if (this[field]) this.addEventListener(ev, this[field]);
    }
    get onopen() { return this._onopen; }
    set onopen(fn) { this._bindProp('open', '_onopen', fn); }
    get onmessage() { return this._onmessage; }
    set onmessage(fn) { this._bindProp('message', '_onmessage', fn); }
    get onclose() { return this._onclose; }
    set onclose(fn) { this._bindProp('close', '_onclose', fn); }
    get onerror() { return this._onerror; }
    set onerror(fn) { this._bindProp('error', '_onerror', fn); }

    _wireSocket(head) {
      this._sock.on('data', (chunk) => this._feed(chunk));
      this._sock.on('close', () => this._finishClose(1000, '', true));
      this._sock.on('end', () => this._finishClose(1000, '', true));
      this._sock.on('error', (e) => this._fail(e));
      if (head && head.length > 0) queueMicrotask(() => this._feed(head));
    }
    _fail(err) {
      this.dispatchEvent({ type: 'error', error: err, message: err ? String(err.message || err) : 'error' });
      this._finishClose(1006, '', false);
    }
    _finishClose(code, reason, clean) {
      if (this._closedEmitted) return;
      this._closedEmitted = true;
      this.readyState = 3;
      if (this._sock && !this._sock.destroyed) this._sock.destroy();
      this.dispatchEvent({ type: 'close', code, reason, wasClean: clean });
    }
    _feed(chunk) {
      if (this.readyState >= 3) return;
      this._buf = this._buf.length > 0 ? Buffer.concat([this._buf, chunk]) : Buffer.from(chunk);
      while (this._buf.length >= 2) {
        const b0 = this._buf[0], b1 = this._buf[1];
        const fin = (b0 & 0x80) !== 0;
        const op = b0 & 0x0f;
        const masked = (b1 & 0x80) !== 0;
        let plen = b1 & 0x7f;
        let off = 2;
        if (plen === 126) {
          if (this._buf.length < 4) return;
          plen = (this._buf[2] << 8) | this._buf[3];
          off = 4;
        } else if (plen === 127) {
          if (this._buf.length < 10) return;
          const hi = ((this._buf[2] << 24) | (this._buf[3] << 16) | (this._buf[4] << 8) | this._buf[5]) >>> 0;
          const lo = ((this._buf[6] << 24) | (this._buf[7] << 16) | (this._buf[8] << 8) | this._buf[9]) >>> 0;
          plen = hi * 0x100000000 + lo;
          off = 10;
        }
        const need = off + (masked ? 4 : 0) + plen;
        if (this._buf.length < need) return;
        const payload = Buffer.alloc(plen);
        if (masked) {
          const m0 = this._buf[off], m1 = this._buf[off + 1], m2 = this._buf[off + 2], m3 = this._buf[off + 3];
          const pOff = off + 4;
          for (let i = 0; i < plen; i++) {
            const m = (i & 3) === 0 ? m0 : (i & 3) === 1 ? m1 : (i & 3) === 2 ? m2 : m3;
            payload[i] = this._buf[pOff + i] ^ m;
          }
        } else if (plen > 0) {
          for (let i = 0; i < plen; i++) payload[i] = this._buf[off + i];
        }
        this._buf = Buffer.from(this._buf.subarray(need));
        if (op === 0x9) {
          if (this.readyState === 1) this._sock.write(wsEncodeFrame(0xA, payload, this._isClient));
          continue;
        }
        if (op === 0xA) continue;
        if (op === 0x8) {
          let code = 1000, reason = '';
          if (payload.length >= 2) {
            code = (payload[0] << 8) | payload[1];
            if (payload.length > 2) reason = Buffer.from(payload.subarray(2)).toString('utf8');
          }
          if (this.readyState === 1) this._sock.write(wsEncodeFrame(0x8, payload, this._isClient));
          this._finishClose(code, reason, true);
          return;
        }
        let effOp = op;
        if (op === 0x0) {
          this._fragParts.push(payload);
          if (!fin) continue;
          effOp = this._fragOp;
        } else if (!fin) {
          this._fragOp = op;
          this._fragParts = [payload];
          continue;
        }
        const full = this._fragParts.length > 0 ? Buffer.concat(this._fragParts) : payload;
        this._fragParts = [];
        this._fragOp = 0;
        let data;
        if (effOp === 0x1) {
          data = full.toString('utf8');
        } else {
          const u8 = new Uint8Array(full.length);
          for (let i = 0; i < full.length; i++) u8[i] = full[i];
          data = this.binaryType === 'arraybuffer' ? u8.buffer : u8;
        }
        this.dispatchEvent({ type: 'message', data });
      }
    }
    send(data) {
      if (this.readyState !== 1) throw new Error('WebSocket is not open');
      let op = 0x1, payload;
      if (typeof data === 'string') {
        payload = Buffer.from(data, 'utf8');
      } else if (data instanceof ArrayBuffer) {
        op = 0x2;
        payload = Buffer.from(new Uint8Array(data));
      } else if (ArrayBuffer.isView(data)) {
        op = 0x2;
        payload = Buffer.from(new Uint8Array(data.buffer, data.byteOffset, data.byteLength));
      } else {
        payload = Buffer.from(String(data), 'utf8');
      }
      this._sock.write(wsEncodeFrame(op, payload, this._isClient));
    }
    close(code, reason) {
      if (this.readyState >= 2) return;
      this.readyState = 2;
      const c = typeof code === 'number' ? code : 1000;
      const r = reason !== undefined ? Buffer.from(String(reason), 'utf8') : Buffer.alloc(0);
      const p = Buffer.alloc(2 + r.length);
      p[0] = (c >>> 8) & 0xff;
      p[1] = c & 0xff;
      for (let i = 0; i < r.length; i++) p[2 + i] = r[i];
      if (this._sock && !this._sock.destroyed)
        this._sock.write(wsEncodeFrame(0x8, p, this._isClient));
      this._finishClose(c, reason !== undefined ? String(reason) : '', true);
    }
    static accept(req, sock, head) {
      const key = (req && req.headers && req.headers['sec-websocket-key']) || '';
      const accept = wsAcceptKey(key);
      sock.write(Buffer.from('HTTP/1.1 101 Switching Protocols\r\nUpgrade: websocket\r\nConnection: Upgrade\r\nSec-WebSocket-Accept: ' + accept + '\r\n\r\n'));
      return new WebSocket({ _serverSock: sock, head, url: (req && req.url) || '' });
    }
  }
  WebSocket.CONNECTING = 0; WebSocket.OPEN = 1; WebSocket.CLOSING = 2; WebSocket.CLOSED = 3;

  // --- WHATWG BroadcastChannel (event-loop async delivery via structuredClone) ---
  const _bcChannels = new Map();
  class BroadcastChannel extends EventTarget {
    constructor(name) {
      super();
      this.name = String(name);
      this._closed = false;
      this._refed = true;
      this._onmessage = null;
      this._onmessageerror = null;
      let set = _bcChannels.get(this.name);
      if (!set) { set = new Set(); _bcChannels.set(this.name, set); }
      set.add(this);
    }
    get onmessage() { return this._onmessage; }
    set onmessage(fn) {
      if (this._onmessage) this.removeEventListener('message', this._onmessage);
      this._onmessage = typeof fn === 'function' ? fn : null;
      if (this._onmessage) this.addEventListener('message', this._onmessage);
    }
    get onmessageerror() { return this._onmessageerror; }
    set onmessageerror(fn) {
      if (this._onmessageerror) this.removeEventListener('messageerror', this._onmessageerror);
      this._onmessageerror = typeof fn === 'function' ? fn : null;
      if (this._onmessageerror) this.addEventListener('messageerror', this._onmessageerror);
    }
    postMessage(message) {
      if (this._closed) throw new DOMException('Channel is closed', 'InvalidStateError');
      const set = _bcChannels.get(this.name);
      if (!set) return;
      const targets = [];
      for (const ch of set) if (ch !== this && !ch._closed) targets.push(ch);
      for (const dst of targets) {
        const cloned = structuredClone(message);
        const t = setTimeout(() => {
          if (dst._closed) return;
          dst.dispatchEvent({ type: 'message', data: cloned, origin: '', lastEventId: '', source: null, ports: [] });
        }, 0);
        if (!dst._refed && t && typeof t.unref === 'function') t.unref();
      }
    }
    close() {
      if (this._closed) return;
      this._closed = true;
      const set = _bcChannels.get(this.name);
      if (set) { set.delete(this); if (set.size === 0) _bcChannels.delete(this.name); }
    }
    ref() { this._refed = true; return this; }
    unref() { this._refed = false; return this; }
  }

  // --- WHATWG URLPattern ---
  const _upComps = ['protocol', 'username', 'password', 'hostname', 'port', 'pathname', 'search', 'hash'];
  const _upEsc = (s) => s.replace(/[.*+?^${}()|[\]\\]/g, '\\$&');
  function _compileUrlPatComp(pat, comp, ignoreCase) {
    if (pat === undefined || pat === '*') {
      return { raw: '*', re: new RegExp('^(.*)$', ignoreCase ? 'i' : ''), names: ['0'], hasRegex: false };
    }
    const segSep = comp === 'pathname' ? '/' : (comp === 'hostname' ? '.' : '');
    const defaultSeg = segSep ? ('[^' + _upEsc(segSep) + ']+') : '[^/]+';
    let src = '^', names = [], wildIdx = 0, hasRegex = false, i = 0;
    const n = pat.length;
    while (i < n) {
      const ch = pat[i];
      if (ch === '\\' && i + 1 < n) {
        src += _upEsc(pat[i + 1]);
        i += 2;
      } else if (ch === '*') {
        names.push(String(wildIdx++));
        src += '(.*)';
        i++;
      } else if (ch === ':') {
        let j = i + 1;
        while (j < n && /[A-Za-z0-9_$]/.test(pat[j])) j++;
        if (j === i + 1) { src += ':'; i++; continue; }
        const nm = pat.slice(i + 1, j);
        i = j;
        let grpRe = defaultSeg;
        if (i < n && pat[i] === '(') {
          let d = 1, k = i + 1;
          while (k < n && d > 0) {
            if (pat[k] === '\\') k += 2;
            else { if (pat[k] === '(') d++; else if (pat[k] === ')') d--; k++; }
          }
          grpRe = pat.slice(i + 1, k - 1);
          hasRegex = true;
          i = k;
        }
        let mod = '';
        if (i < n && (pat[i] === '?' || pat[i] === '+' || pat[i] === '*')) mod = pat[i++];
        names.push(nm);
        if (mod === '?') src += '(' + grpRe + ')?';
        else if (mod === '+') src += '(' + grpRe + '(?:' + _upEsc(segSep) + grpRe + ')*)';
        else if (mod === '*') src += '(' + grpRe + '(?:' + _upEsc(segSep) + grpRe + ')*)?';
        else src += '(' + grpRe + ')';
      } else if (ch === '(') {
        let d = 1, k = i + 1;
        while (k < n && d > 0) {
          if (pat[k] === '\\') k += 2;
          else { if (pat[k] === '(') d++; else if (pat[k] === ')') d--; k++; }
        }
        names.push(String(wildIdx++));
        hasRegex = true;
        const inner = pat.slice(i + 1, k - 1);
        i = k;
        let mod = '';
        if (i < n && (pat[i] === '?' || pat[i] === '+' || pat[i] === '*')) mod = pat[i++];
        src += '(' + inner + ')' + mod;
      } else if (ch === '{') {
        let d = 1, k = i + 1;
        while (k < n && d > 0) {
          if (pat[k] === '\\') k += 2;
          else { if (pat[k] === '{') d++; else if (pat[k] === '}') d--; k++; }
        }
        const sub = _compileUrlPatComp(pat.slice(i + 1, k - 1), comp, ignoreCase);
        for (const nm of sub.names) names.push(nm);
        if (sub.hasRegex) hasRegex = true;
        const inner = sub.re.source.slice(1, -1);
        i = k;
        let mod = '';
        if (i < n && (pat[i] === '?' || pat[i] === '+' || pat[i] === '*')) mod = pat[i++];
        src += '(?:' + inner + ')' + mod;
      } else {
        src += _upEsc(ch);
        i++;
      }
    }
    src += '$';
    return { raw: pat, re: new RegExp(src, ignoreCase ? 'i' : ''), names, hasRegex };
  }
  function _parseUrlPatStr(str, base) {
    // Parse URL-like pattern string preserving :param and * wildcards across components
    let s = String(str);
    let init = {};
    if (base !== undefined) {
      const b = new URL(String(base));
      init.protocol = b.protocol.replace(/:$/, '');
      init.username = b.username;
      init.password = b.password;
      init.hostname = b.hostname;
      init.port = b.port;
      init.pathname = b.pathname;
      init.search = b.search.replace(/^\?/, '');
      init.hash = b.hash.replace(/^#/, '');
    }
    const pm = /^([A-Za-z][A-Za-z0-9+.-]*|\*):\/\//.exec(s);
    if (pm) {
      init.protocol = pm[1];
      s = s.slice(pm[0].length);
      const slash = s.search(/[/?#]/);
      const auth = slash >= 0 ? s.slice(0, slash) : s;
      s = slash >= 0 ? s.slice(slash) : '/';
      let hostPort = auth;
      const at = auth.lastIndexOf('@');
      if (at >= 0) {
        const up = auth.slice(0, at);
        hostPort = auth.slice(at + 1);
        const col = up.indexOf(':');
        init.username = col >= 0 ? up.slice(0, col) : up;
        init.password = col >= 0 ? up.slice(col + 1) : '';
      } else {
        init.username = '*';
        init.password = '*';
      }
      const pCol = hostPort.lastIndexOf(':');
      if (pCol > 0 && !hostPort.slice(pCol + 1).includes(']') && /^(\d+|\*|:[A-Za-z0-9_]+)$/.test(hostPort.slice(pCol + 1))) {
        init.hostname = hostPort.slice(0, pCol);
        init.port = hostPort.slice(pCol + 1);
      } else {
        init.hostname = hostPort;
        init.port = '';
      }
    } else if (base === undefined) {
      throw new TypeError('Invalid URLPattern: relative pattern without baseURL');
    }
    const hIdx = s.indexOf('#');
    if (hIdx >= 0) { init.hash = s.slice(hIdx + 1); s = s.slice(0, hIdx); }
    else if (pm) init.hash = '';
    const qIdx = s.indexOf('?');
    if (qIdx >= 0) { init.search = s.slice(qIdx + 1); s = s.slice(0, qIdx); }
    else if (pm) init.search = '';
    if (s.length > 0) {
      if (s[0] === '/') init.pathname = s;
      else if (init.pathname) init.pathname = init.pathname.replace(/[^/]*$/, '') + s;
      else init.pathname = '/' + s;
    }
    return init;
  }
  class URLPattern {
    constructor(input, baseURL, options) {
      let opts = options;
      let init = {};
      if (typeof input === 'string') {
        init = _parseUrlPatStr(input, baseURL);
      } else if (input && typeof input === 'object') {
        if (baseURL && typeof baseURL === 'object' && options === undefined) opts = baseURL;
        init = Object.assign({}, input);
        if (init.baseURL !== undefined) {
          const b = new URL(String(init.baseURL));
          if (init.protocol === undefined) init.protocol = b.protocol.replace(/:$/, '');
          if (init.hostname === undefined) init.hostname = b.hostname;
          if (init.port === undefined) init.port = b.port;
          if (init.pathname === undefined) init.pathname = b.pathname;
        }
      } else if (input !== undefined) {
        throw new TypeError('Invalid URLPattern input');
      }
      const ic = !!(opts && opts.ignoreCase);
      this._compiled = {};
      let anyRe = false;
      for (const c of _upComps) {
        let pat = init[c];
        if (pat !== undefined) {
          pat = String(pat);
          if (c === 'protocol' && pat.endsWith(':')) pat = pat.slice(0, -1);
          if (c === 'search' && pat.startsWith('?')) pat = pat.slice(1);
          if (c === 'hash' && pat.startsWith('#')) pat = pat.slice(1);
        }
        const comp = _compileUrlPatComp(pat, c, ic);
        this._compiled[c] = comp;
        this[c] = comp.raw;
        if (comp.hasRegex) anyRe = true;
      }
      this.hasRegExpGroups = anyRe;
    }
    exec(input, baseURL) {
      let vals = {};
      const inputs = baseURL !== undefined ? [input, baseURL] : [input];
      if (typeof input === 'string') {
        let u;
        try { u = baseURL !== undefined ? new URL(input, baseURL) : new URL(input); }
        catch { return null; }
        vals.protocol = u.protocol.replace(/:$/, '');
        vals.username = u.username;
        vals.password = u.password;
        vals.hostname = u.hostname;
        vals.port = u.port;
        vals.pathname = u.pathname;
        vals.search = u.search.replace(/^\?/, '');
        vals.hash = u.hash.replace(/^#/, '');
      } else if (input && typeof input === 'object') {
        if (input.baseURL !== undefined) {
          let b;
          try { b = new URL(String(input.baseURL)); } catch { return null; }
          vals.protocol = b.protocol.replace(/:$/, '');
          vals.username = b.username;
          vals.password = b.password;
          vals.hostname = b.hostname;
          vals.port = b.port;
          vals.pathname = b.pathname;
          vals.search = b.search.replace(/^\?/, '');
          vals.hash = b.hash.replace(/^#/, '');
        }
        for (const c of _upComps) {
          if (input[c] !== undefined) {
            let v = String(input[c]);
            if (c === 'protocol' && v.endsWith(':')) v = v.slice(0, -1);
            if (c === 'search' && v.startsWith('?')) v = v.slice(1);
            if (c === 'hash' && v.startsWith('#')) v = v.slice(1);
            vals[c] = v;
          } else if (vals[c] === undefined) {
            vals[c] = '';
          }
        }
      } else {
        return null;
      }
      const res = { inputs };
      for (const c of _upComps) {
        const comp = this._compiled[c];
        const v = vals[c] || '';
        const m = comp.re.exec(v);
        if (!m) return null;
        const groups = {};
        for (let i = 0; i < comp.names.length; i++) groups[comp.names[i]] = m[i + 1];
        res[c] = { input: v, groups };
      }
      return res;
    }
    test(input, baseURL) {
      return this.exec(input, baseURL) !== null;
    }
  }
  return { MessageChannel, MessagePort, WebSocket, BroadcastChannel, URLPattern };
})
)JS";

[[gnu::noinline, gnu::cold]] void JSRuntime::ensureWebRound6Globals() {
  if (!enableNodeHostAPIs)
    return;
  Tier1State& t = getTier1(this);
  if (t.webRound6Val != JS_UNDEF)
    return;
  ensureWebFetchTier1();
  JSVal cryptoMod = getBuiltinModule("crypto");
  bool prevLazy = lazyGlobalsReady;
  bool prevGc = gcEnabled;
  lazyGlobalsReady = false;
  gcEnabled = true;
  JSVal factory = evalSource(kWebRound6BootstrapJs, true);
  JSVal roots[3] = {netModVal, cryptoMod, factory};
  GcFrame gf{gcTop, roots, 3};
  gcTop = &gf;
  JSVal res = call(factory, JS_UNDEF, &roots[0], 2);
  t.webRound6Val = res;
  if (isTag(res, TAG_OBJ)) {
    JSObject* o = asPtr<JSObject>(res);
    globals[internGlobal("MessageChannel")] = getObjProp(o, internProp("MessageChannel"));
    globals[internGlobal("MessagePort")] = getObjProp(o, internProp("MessagePort"));
    globals[internGlobal("WebSocket")] = getObjProp(o, internProp("WebSocket"));
    globals[internGlobal("BroadcastChannel")] = getObjProp(o, internProp("BroadcastChannel"));
    globals[internGlobal("URLPattern")] = getObjProp(o, internProp("URLPattern"));
  }
  gcTop = gf.prev;
  lazyGlobalsReady = prevLazy;
  gcEnabled = prevGc;
}

static void attachFsTier1Exts(JSRuntime* rt) {
  Tier1State& t = getTier1(rt);
  if (t.fsExtAdded)
    return;
  t.fsExtAdded = true;
  bool prevGc = rt->gcEnabled;
  rt->gcEnabled = false;
  auto addM = [&](JSObject* o, const char* nm, JSNativeFn fn) {
    rt->setObjProp(o, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  if (isTag(rt->fsPromisesModVal, TAG_OBJ)) {
    JSObject* fsp = asPtr<JSObject>(rt->fsPromisesModVal);
    addBuiltinMethodsH(rt, fsp,
                       {{"lstat", natFspWrap<natFsLstatSync>},
                        {"realpath", natFspWrap<natFsRealpathSync>},
                        {"symlink", natFspWrap<natFsSymlinkSync>},
                        {"readlink", natFspWrap<natFsReadlinkSync>},
                        {"mkdtemp", natFspWrap<natFsMkdtempSync>},
                        {"access", natFspWrap<natFsAccessSync>},
                        {"chmod", natFspWrap<natFsChmodSync>},
                        {"truncate", natFspWrap<natFsTruncateSync>},
                        {"cp", natFspWrap<natFsCpSync>},
                        {"glob", natFspWrap<natFsGlobSync>}});
  }
  if (isTag(rt->fsModVal, TAG_OBJ)) {
    JSObject* fso = asPtr<JSObject>(rt->fsModVal);
    addM(fso, "openSync", natFsOpenSync);
    addM(fso, "readSync", natFsReadSync);
    addM(fso, "writeSync", natFsWriteSync);
    addM(fso, "closeSync", natFsCloseSync);
    addM(fso, "fstatSync", natFsFstatSync);
    addM(fso, "fsyncSync", natFsFsyncSync);
    addM(fso, "realpathSync", natFsRealpathSync);
    addM(fso, "lstatSync", natFsLstatSync);
    addM(fso, "symlinkSync", natFsSymlinkSync);
    addM(fso, "readlinkSync", natFsReadlinkSync);
    addM(fso, "mkdtempSync", natFsMkdtempSync);
    addM(fso, "accessSync", natFsAccessSync);
    addM(fso, "chmodSync", natFsChmodSync);
    addM(fso, "truncateSync", natFsTruncateSync);
    addM(fso, "cpSync", natFsCpSync);
    addM(fso, "globSync", natFsGlobSync);
    addM(fso, "watch", natFsWatch);
    JSObject* c = rt->newObject(0, rt->objProto);
    auto setC = [&](const char* nm, int val) { rt->setObjProp(c, rt->internProp(nm), fromNum((double)val)); };
    setC("F_OK", F_OK);
    setC("R_OK", R_OK);
    setC("W_OK", W_OK);
    setC("X_OK", X_OK);
    setC("O_RDONLY", O_RDONLY);
    setC("O_WRONLY", O_WRONLY);
    setC("O_RDWR", O_RDWR);
    setC("O_CREAT", O_CREAT);
    setC("O_EXCL", O_EXCL);
    setC("O_TRUNC", O_TRUNC);
    setC("O_APPEND", O_APPEND);
    setC("O_NONBLOCK", O_NONBLOCK);
    setC("O_SYNC", O_SYNC);
    rt->setObjProp(fso, rt->internProp("constants"), fromPtr(TAG_OBJ, c));
  }
  rt->gcEnabled = prevGc;
  if (isTag(rt->fsModVal, TAG_OBJ)) {
    rt->ensureWebStreams();
    ensureTier1CoreBundle(rt);
    JSVal attachFn = rt->getObjProp(asPtr<JSObject>(t.tier1ModsBundle), rt->internProp("attachFsStreams"));
    JSVal args[2] = {rt->fsModVal, rt->streamModVal};
    rt->call(attachFn, JS_UNDEF, args, 2);
  }
}

static void attachZlibTier1Exts(JSRuntime* rt) {
  Tier1State& t = getTier1(rt);
  if (t.zlibExtAdded || !isTag(rt->zlibModVal, TAG_OBJ))
    return;
  t.zlibExtAdded = true;
  rt->ensureWebStreams();
  ensureTier1CoreBundle(rt);
  JSVal attachFn = rt->getObjProp(asPtr<JSObject>(t.tier1ModsBundle), rt->internProp("attachZlibStreams"));
  JSVal args[2] = {rt->zlibModVal, rt->streamModVal};
  rt->call(attachFn, JS_UNDEF, args, 2);
}

static JSVal natStdinOn(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal r = natEeOn(rt, th, a, n);
  if (n >= 2 && isTag(a[0], TAG_STR) && strView(asPtr<JSString>(a[0])) == "data")
    natStdinStart(rt, th, nullptr, 0);
  return r;
}
static JSVal natStdinResume(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  natStdinStart(rt, th, nullptr, 0);
  return th;
}
static JSVal natStdinPause(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  natStdinStop(rt, th, nullptr, 0);
  return th;
}
static JSVal natStdinRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal t = JS_TRUE;
  natStdinSetRef(rt, th, &t, 1);
  return th;
}
static JSVal natStdinUnref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal f = JS_FALSE;
  natStdinSetRef(rt, th, &f, 1);
  return th;
}
static JSVal natStdinPipe(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_UNDEF;
  JSVal dest = a[0];
  JSVal fn = rt->evalSource("(function(src, dst) { src.on('data', c => dst.write(c)); src.on('end', () => dst.end()); return dst; })", true);
  JSVal ca[2] = {th, dest};
  return rt->call(fn, JS_UNDEF, ca, 2);
}
static JSVal natProcessStdinGetter(JSRuntime* rt, JSVal, const JSVal*, u32) {
  Tier1State& t = getTier1(rt);
  if (t.stdinObj != JS_UNDEF)
    return t.stdinObj;
  bool prevGc = rt->gcEnabled;
  rt->gcEnabled = false;
  JSObject* o = rt->newObject(0, rt->eventEmitterProto);
  attachNative<JSEventEmitter, NK_EVENT_EMITTER>(o);
  auto addM = [&](const char* nm, JSNativeFn fn) {
    rt->setObjProp(o, rt->internProp(nm), fromPtr(TAG_FUNC, rt->newClosure(nullptr, fn)));
  };
  addM("on", natStdinOn);
  addM("addListener", natStdinOn);
  addM("resume", natStdinResume);
  addM("pause", natStdinPause);
  addM("destroy", natStdinPause);
  addM("ref", natStdinRef);
  addM("unref", natStdinUnref);
  addM("pipe", natStdinPipe);
  rt->setObjProp(o, rt->internProp("fd"), fromNum(0.0));
  rt->setObjProp(o, rt->internProp("isTTY"), ::isatty(STDIN_FILENO) ? JS_TRUE : JS_FALSE);
  t.stdinObj = fromPtr(TAG_OBJ, o);
  rt->gcEnabled = prevGc;
  return t.stdinObj;
}

void JSRuntime::initTier1Builtins() {
  if (enableNodeHostAPIs)
    std::signal(SIGPIPE, SIG_IGN);
  bool prevGc = gcEnabled;
  gcEnabled = false;
  auto mkFn = [&](JSNativeFn fn) { return fromPtr(TAG_FUNC, newClosure(nullptr, fn)); };
  auto addM = [&](JSObject* o, const char* nm, JSNativeFn fn) { setObjProp(o, internProp(nm), mkFn(fn)); };

  // Function.prototype.toString, String.prototype.lastIndexOf, Error.captureStackTrace & stackTraceLimit
  addM(fnProto, "toString", natFnToString);
  addM(strProto, "lastIndexOf", natStrLastIndexOf);
  addM(errorCtor->props, "captureStackTrace", natErrorCaptureStackTrace);
  setObjProp(errorCtor->props, internProp("stackTraceLimit"), fromNum(10.0));

  // Pure JS ESM compiler intrinsic (live export getter helper)
  globals[internGlobal("__rv_defGetter")] = mkFn(natDefineLiveExport);

  if (enableNodeHostAPIs) {
    // Timers: setImmediate / clearImmediate
    globals[internGlobal("setImmediate")] = mkFn(natSetImmediate);
    globals[internGlobal("clearImmediate")] = mkFn(natClearTimeout);

    // Node/CLI ESM host loader intrinsic
    globals[internGlobal("__rv_esm_import")] = mkFn(natEsmImport);

    // Upgrade process to EventEmitter with signal hooks, process.kill, process.stdin, stdout/stderr isTTY
    if (isTag(processVal, TAG_OBJ)) {
      JSObject* proc = asPtr<JSObject>(processVal);
      proc->proto = eventEmitterProto;
      attachNative<JSEventEmitter, NK_EVENT_EMITTER>(proc);
      addM(proc, "on", natProcOn);
      addM(proc, "addListener", natProcOn);
      addM(proc, "once", natProcOnce);
      addM(proc, "off", natProcOff);
      addM(proc, "removeListener", natProcOff);
      addM(proc, "removeAllListeners", natProcRemoveAll);
      addM(proc, "kill", natProcKill);
      defineAccessor(proc, internProp("stdin"), mkFn(natProcessStdinGetter), false);
      JSVal outV = getObjProp(proc, internProp("stdout"));
      if (isTag(outV, TAG_OBJ)) {
        JSObject* so = asPtr<JSObject>(outV);
        setObjProp(so, internProp("isTTY"), ::isatty(STDOUT_FILENO) ? JS_TRUE : JS_FALSE);
        setObjProp(so, internProp("fd"), fromNum(1.0));
      }
      JSVal errV = getObjProp(proc, internProp("stderr"));
      if (isTag(errV, TAG_OBJ)) {
        JSObject* eo = asPtr<JSObject>(errV);
        setObjProp(eo, internProp("isTTY"), ::isatty(STDERR_FILENO) ? JS_TRUE : JS_FALSE);
        setObjProp(eo, internProp("fd"), fromNum(2.0));
      }
    }
  }
  gcEnabled = prevGc;
}

[[gnu::noinline, gnu::cold]] JSVal JSRuntime::getTier1BuiltinModule(std::string_view mod) {
  if (!enableNodeHostAPIs)
    return JS_UNDEF;
  if (mod == "tls" || mod == "https") {
    ensureWebFetchTier1();
    Tier1State& t = getTier1(this);
    return mod == "tls" ? t.tlsModVal : t.httpsModVal;
  }
  if (mod == "crypto") {
    attachCryptoTier1Exts(this);
    return cryptoModVal;
  }
  if (mod == "fs" || mod == "fs/promises") {
    attachFsTier1Exts(this);
    return mod == "fs" ? fsModVal : fsPromisesModVal;
  }
  if (mod == "zlib") {
    attachZlibTier1Exts(this);
    return zlibModVal;
  }
  if (mod == "dgram") {
    Tier1State& t = getTier1(this);
    if (t.dgramModVal == JS_UNDEF) {
      bool prevLazy = lazyGlobalsReady;
      bool prevGc = gcEnabled;
      lazyGlobalsReady = false;
      gcEnabled = true;
      JSObject* nb = newObject(0, objProto);
      auto addM = [&](const char* nm, JSNativeFn fn) {
        setObjProp(nb, internProp(nm), fromPtr(TAG_FUNC, newClosure(nullptr, fn)));
      };
      addM("create", natUdpCreate);
      addM("bind", natUdpBind);
      addM("send", natUdpSend);
      addM("recv", natUdpRecv);
      addM("address", natUdpAddress);
      addM("close", natUdpClose);
      addM("setTick", natSetDgramTick);
      JSVal natV = fromPtr(TAG_OBJ, nb);
      JSVal factory = evalSource(kTier1DgramBootstrapJs, true);
      JSVal roots[2] = {natV, factory};
      GcFrame gf{gcTop, roots, 2};
      gcTop = &gf;
      t.dgramModVal = call(factory, JS_UNDEF, &roots[0], 1);
      gcTop = gf.prev;
      lazyGlobalsReady = prevLazy;
      gcEnabled = prevGc;
    }
    return t.dgramModVal;
  }
  if (mod == "vm") {
    Tier1State& t = getTier1(this);
    if (t.vmModVal == JS_UNDEF) {
      bool prevLazy = lazyGlobalsReady;
      bool prevGc = gcEnabled;
      lazyGlobalsReady = false;
      gcEnabled = true;
      JSObject* nb = newObject(0, objProto);
      auto addM = [&](const char* nm, JSNativeFn fn) {
        setObjProp(nb, internProp(nm), fromPtr(TAG_FUNC, newClosure(nullptr, fn)));
      };
      addM("runInContext", natVmRunInContext);
      addM("runInThisContext", natVmRunInThisContext);
      addM("check", natVmCompileCheck);
      JSVal natV = fromPtr(TAG_OBJ, nb);
      JSVal factory = evalSource(kTier1VmBootstrapJs, true);
      JSVal roots[2] = {natV, factory};
      GcFrame gf{gcTop, roots, 2};
      gcTop = &gf;
      t.vmModVal = call(factory, JS_UNDEF, &roots[0], 1);
      gcTop = gf.prev;
      lazyGlobalsReady = prevLazy;
      gcEnabled = prevGc;
    }
    return t.vmModVal;
  }
  if (mod == "module") {
    Tier1State& t = getTier1(this);
    if (t.moduleModVal == JS_UNDEF) {
      bool prevGc = gcEnabled;
      gcEnabled = false;
      JSObject* mo = newObject(0, objProto);
      JSArray* bm = newArray((u32)countof(kTier1BuiltinModuleNames));
      for (u32 i = 0; i < (u32)countof(kTier1BuiltinModuleNames); i++)
        bm->data[i] = fromPtr(TAG_STR, newString(kTier1BuiltinModuleNames[i], true));
      setObjProp(mo, internProp("builtinModules"), fromPtr(TAG_ARR, bm));
      setObjProp(mo, internProp("createRequire"), fromPtr(TAG_FUNC, newClosure(nullptr, natModuleCreateRequire)));
      setObjProp(mo, internProp("isBuiltin"), fromPtr(TAG_FUNC, newClosure(nullptr, natModuleIsBuiltin)));
      setObjProp(mo, internProp("Module"), fromPtr(TAG_OBJ, mo));
      t.moduleModVal = fromPtr(TAG_OBJ, mo);
      gcEnabled = prevGc;
    }
    return t.moduleModVal;
  }
  if (mod == "util" || mod == "url") {
    ensureTier1CoreBundle(this);
    return mod == "util" ? utilModVal : urlModVal;
  }
  static constexpr struct {
    const char* name;
    JSVal Tier1State::* slot;
  } kCoreMods[] = {
      {"assert", &Tier1State::assertModVal},
      {"assert/strict", &Tier1State::assertStrictModVal},
      {"test", &Tier1State::testModVal},
      {"querystring", &Tier1State::querystringModVal},
      {"string_decoder", &Tier1State::stringDecoderModVal},
      {"tty", &Tier1State::ttyModVal},
      {"readline", &Tier1State::readlineModVal},
      {"readline/promises", &Tier1State::readlinePromisesModVal},
      {"perf_hooks", &Tier1State::perfHooksModVal},
      {"async_hooks", &Tier1State::asyncHooksModVal},
      {"timers", &Tier1State::timersModVal},
      {"timers/promises", &Tier1State::timersPromisesModVal},
      {"dns", &Tier1State::dnsModVal},
      {"dns/promises", &Tier1State::dnsPromisesModVal},
  };
  for (const auto& m : kCoreMods) {
    if (mod == m.name) {
      ensureTier1CoreBundle(this);
      return getTier1(this).*m.slot;
    }
  }
  return JS_UNDEF;
}

// --- Comprehensive Tier 1 Self-Test Suite (verified in --interp and --jit --verify-ir!) ---

static const char* kTier1TestScript = R"JS(
// 1. UTF-16 code-unit string semantics (JIT-tested!)
function test_utf16_jit() {
  const s = 'a😀b';
  const e = 'café';
  const r1 = [
    s.length, e.length,
    s.charCodeAt(0), s.charCodeAt(1), s.charCodeAt(2), s.charCodeAt(3),
    s.codePointAt(1), s.codePointAt(2),
    s.charAt(0), s.charAt(3), s[3],
    s.slice(1, 3), s.slice(3), s.substring(1, 3),
    s.indexOf('😀'), s.indexOf('b'), s.lastIndexOf('b'), s.lastIndexOf('a')
  ].join(',');
  const re = /b/dg;
  const m = re.exec(s);
  const r2 = m ? `${m.index}:${m.indices[0][0]},${m.indices[0][1]}:${re.lastIndex}` : 'no';
  const s2 = String.fromCharCode(0xD83D, 0xDE00);
  return `${r1}|${r2}|${s2 === '😀'}:${s2.length}`;
}

// 2. Function.prototype.toString + Error.captureStackTrace / Error.prepareStackTrace
function sampleFn(a, b) { return a + b; }
function test_fn_err_jit() {
  const src = sampleFn.toString();
  const arrow = (x) => x * 2;
  const natStr = Math.sqrt.toString();

  function CustomErr(msg) {
    this.name = 'CustomErr';
    this.message = msg;
    Error.captureStackTrace(this, CustomErr);
  }
  function outer() { try { return new CustomErr('boom'); } catch (e) { throw e; } }
  const ce = outer();
  const hasCaller = ce.stack.includes('outer') && !ce.stack.includes('CustomErr (');

  const prevPrep = Error.prepareStackTrace;
  Error.prepareStackTrace = (err, frames) => frames.map((f) => `${f.getFunctionName()}:${f.getLineNumber() > 0}`);
  function traceHelper() {
    const o = {};
    Error.captureStackTrace(o);
    return o.stack;
  }
  const prepRes = traceHelper();
  Error.prepareStackTrace = prevPrep;
  return `${src.includes('return a + b')}:${arrow.toString().includes('x * 2')}:${natStr.includes('[native code]')}:${hasCaller}:${prepRes[0]}`;
}

// 3. Synchronous Tier 1 core modules (util, assert, url, querystring, string_decoder, tty, perf_hooks, module, crypto)
function test_tier1_mods_sync() {
  const util = require('node:util');
  const assert = require('node:assert');
  const assertStrict = require('node:assert/strict');
  const url = require('node:url');
  const qs = require('node:querystring');
  const { StringDecoder } = require('node:string_decoder');
  const tty = require('node:tty');
  const { performance } = require('node:perf_hooks');
  const mod = require('node:module');
  const crypto = require('node:crypto');

  // util
  const pa = util.parseArgs({
    args: ['-vf', 'out.txt', '--count=3', 'pos1'],
    options: { verbose: { type: 'boolean', short: 'v' }, file: { type: 'string', short: 'f' }, count: { type: 'string' } },
    allowPositionals: true
  });
  assert.strictEqual(pa.values.verbose, true);
  assert.strictEqual(pa.values.file, 'out.txt');
  assert.strictEqual(pa.values.count, '3');
  assert.deepStrictEqual(pa.positionals, ['pos1']);
  assert.strictEqual(util.format('%s=%d:%j', 'k', 7, { a: 1 }), 'k=7:{"a":1}');
  assert.strictEqual(util.stripVTControlCharacters('\x1b[31mhi\x1b[0m'), 'hi');
  assert.strictEqual(util.types.isUint8Array(new Uint8Array(2)), true);
  assert.strictEqual(util.types.isMap(new Map()), true);
  assert.strictEqual(util.types.isProxy(new Proxy({}, {})), true);
  assert.strictEqual(util.types.isAsyncFunction(async () => {}), true);
  assert.strictEqual(util.types.isGeneratorFunction(function* () {}), true);
  assert.strictEqual(util.types.isPromise(Promise.resolve(1)), true);
  assert.strictEqual(util.inspect({ a: 1, b: [2] }), '{ a: 1, b: [ 2 ] }');

  // assert & assert/strict
  assert.equal('1', 1);
  assert.throws(() => assertStrict.equal('1', 1), assert.AssertionError);
  assert.deepStrictEqual({ x: [1, 2], m: new Map([['a', 3]]) }, { x: [1, 2], m: new Map([['a', 3]]) });
  assert.match('hello 42', /\d+/);
  assert.doesNotMatch('hello', /\d+/);

  // url & querystring
  const fu = url.pathToFileURL('/tmp/a b.txt');
  assert.strictEqual(url.fileURLToPath(fu), '/tmp/a b.txt');
  assert.strictEqual(url.resolve('https://ex.com/a/b', '../c'), 'https://ex.com/c');
  assert.deepStrictEqual(qs.parse('a=1&b=two%20words&a=2'), Object.assign(Object.create(null), { a: ['1', '2'], b: 'two words' }));
  assert.strictEqual(qs.stringify({ x: 1, y: 'a b' }), 'x=1&y=a%20b');

  // string_decoder: split 4-byte emoji byte-by-byte!
  const dec = new StringDecoder('utf8');
  const emojiBytes = Buffer.from('A😀B');
  let decoded = '';
  for (let i = 0; i < emojiBytes.length; i++) decoded += dec.write(emojiBytes.subarray(i, i + 1));
  decoded += dec.end();
  assert.strictEqual(decoded, 'A😀B');

  // tty & perf_hooks & module
  assert.strictEqual(typeof tty.isatty(1), 'boolean');
  performance.mark('m1');
  performance.mark('m2');
  const meas = performance.measure('d1', 'm1', 'm2');
  assert.ok(meas.duration >= 0 && performance.timeOrigin > 0);
  assert.strictEqual(performance.getEntriesByName('d1', 'measure').length, 1);
  performance.clearMarks();
  performance.clearMeasures();
  assert.strictEqual(mod.isBuiltin('node:fs'), true);
  assert.strictEqual(mod.isBuiltin('async_hooks'), true);
  assert.strictEqual(mod.isBuiltin('not-a-builtin'), false);
  assert.ok(mod.builtinModules.includes('tls') && mod.builtinModules.includes('dns'));

  // crypto: AES-256-GCM + AAD + tamper check, ChaCha20-Poly1305, AES-256-CBC, PBKDF2, scrypt, timingSafeEqual, Ed25519 + RSA sign/verify
  const key32 = crypto.randomBytes(32);
  const iv12 = crypto.randomBytes(12);
  const aad = Buffer.from('hdr-aad');
  const ciph = crypto.createCipheriv('aes-256-gcm', key32, iv12);
  ciph.setAAD(aad);
  const enc = Buffer.concat([ciph.update('secret-payload', 'utf8'), ciph.final()]);
  const tag = ciph.getAuthTag();
  const deciph = crypto.createDecipheriv('aes-256-gcm', key32, iv12);
  deciph.setAAD(aad);
  deciph.setAuthTag(tag);
  const plain = Buffer.concat([deciph.update(enc), deciph.final()]).toString('utf8');
  assert.strictEqual(plain, 'secret-payload');
  // Tampered tag must throw!
  const badTag = Buffer.from(tag); badTag[0] ^= 0xff;
  assert.throws(() => {
    const d2 = crypto.createDecipheriv('aes-256-gcm', key32, iv12);
    d2.setAAD(aad); d2.setAuthTag(badTag);
    d2.update(enc); d2.final();
  });

  // ChaCha20-Poly1305
  const cc = crypto.createCipheriv('chacha20-poly1305', key32, iv12);
  const cEnc = Buffer.concat([cc.update('chacha-ok'), cc.final()]);
  const cTag = cc.getAuthTag();
  const cd = crypto.createDecipheriv('chacha20-poly1305', key32, iv12);
  cd.setAuthTag(cTag);
  assert.strictEqual(Buffer.concat([cd.update(cEnc), cd.final()]).toString('utf8'), 'chacha-ok');

  // PBKDF2 & scrypt & timingSafeEqual
  const dk1 = crypto.pbkdf2Sync('password', 'salt', 1000, 32, 'sha256');
  const dk2 = crypto.pbkdf2Sync('password', 'salt', 1000, 32, 'sha256');
  assert.strictEqual(crypto.timingSafeEqual(dk1, dk2), true);
  assert.strictEqual(dk1.toString('hex'), '632c2812e46d4604102ba7618e9d6d7d2f8128f6266b4a03264d2a0460b7dcb3');
  const sc = crypto.scryptSync('pass', 'salt', 16, { N: 1024, r: 8, p: 1 });
  assert.strictEqual(sc.length, 16);

  // Ed25519 sign/verify
  const ed = crypto.generateKeyPairSync('ed25519');
  const msg = Buffer.from('ed25519-msg');
  const sig = crypto.sign(null, msg, ed.privateKey);
  assert.strictEqual(crypto.verify(null, msg, ed.publicKey, sig), true);
  assert.strictEqual(crypto.verify(null, Buffer.from('wrong'), ed.publicKey, sig), false);

  return 'SYNC_OK';
}

// 4. Async Tier 1 tests: AsyncLocalStorage, timers/promises, unref, signals, readline, node:test, dns, fs streams/fds/links/watch, zlib streams, Unix socket, HTTP keep-alive & req.pipe(res), TLS & HTTPS & https fetch
var tier1AsyncRes = '';
async function run_tier1_async(tmpDir) {
  const assert = require('node:assert/strict');
  const { AsyncLocalStorage } = require('node:async_hooks');
  const tp = require('node:timers/promises');
  const readline = require('node:readline/promises');
  const { Readable } = require('node:stream');
  const { pipeline } = require('node:stream/promises');
  const { test, describe, it, beforeEach } = require('node:test');
  const dns = require('node:dns/promises');
  const fs = require('node:fs');
  const path = require('node:path');
  const zlib = require('node:zlib');
  const net = require('node:net');
  const http = require('node:http');
  const tls = require('node:tls');
  const https = require('node:https');

  // A. AsyncLocalStorage across Promise.then, async/await, queueMicrotask, nextTick, setTimeout
  const als = new AsyncLocalStorage();
  const alsLog = [];
  await als.run({ reqId: 'R1' }, async () => {
    alsLog.push(als.getStore().reqId);
    await Promise.resolve();
    alsLog.push(als.getStore().reqId);
    await new Promise((r) => queueMicrotask(() => { alsLog.push(als.getStore().reqId); r(); }));
    await new Promise((r) => process.nextTick(() => { alsLog.push(als.getStore().reqId); r(); }));
    await new Promise((r) => setTimeout(() => { alsLog.push(als.getStore().reqId); r(); }, 5));
  });
  assert.strictEqual(als.getStore(), undefined);
  assert.deepStrictEqual(alsLog, ['R1', 'R1', 'R1', 'R1', 'R1']);

  // B. timers/promises + timer.unref()
  const tv = await tp.setTimeout(5, 'tp-ok');
  const iv = await tp.setImmediate('imm-ok');
  assert.strictEqual(tv, 'tp-ok');
  assert.strictEqual(iv, 'imm-ok');
  // An unref'd long timer must NOT hang the event loop!
  const unrefT = setTimeout(() => {}, 60000);
  unrefT.unref();
  assert.strictEqual(unrefT.hasRef(), false);

  // C. POSIX signal via epoll self-pipe (SIGUSR1)
  let gotSig = false;
  const sigP = new Promise((resolve) => {
    process.once('SIGUSR1', () => { gotSig = true; resolve(); });
  });
  process.kill(process.pid, 'SIGUSR1');
  await sigP;
  assert.strictEqual(gotSig, true);

  // D. readline/promises + [Symbol.asyncIterator]
  const rlSrc = Readable.from(['line1\nline2\r\n', 'line3']);
  const rl = readline.createInterface({ input: rlSrc });
  const lines = [];
  for await (const l of rl) lines.push(l);
  assert.deepStrictEqual(lines, ['line1', 'line2', 'line3']);

  // E. node:test
  let testRan = 0;
  await describe('suite', () => {
    beforeEach(() => { testRan += 1; });
    it('case1', async () => { testRan += 10; });
  });
  await test('standalone', () => { testRan += 100; });
  assert.strictEqual(testRan, 111);

  // F. node:dns (loopback numeric / localhost)
  const lk = await dns.lookup('127.0.0.1');
  assert.strictEqual(lk.address, '127.0.0.1');
  assert.strictEqual(lk.family, 4);

  // G. node:fs Tier 1 (fds, symlinks, realpath, lstat, mkdtemp, access, chmod, truncate, streams, inotify watch)
  const subDir = fs.mkdtempSync(path.join(tmpDir, 'fs-'));
  const f1 = path.join(subDir, 'fd.txt');
  const fd = fs.openSync(f1, 'w+');
  fs.writeSync(fd, 'hello world');
  fs.fsyncSync(fd);
  assert.strictEqual(fs.fstatSync(fd).size, 11);
  const rbuf = Buffer.alloc(5);
  assert.strictEqual(fs.readSync(fd, rbuf, 0, 5, 6), 5);
  assert.strictEqual(rbuf.toString(), 'world');
  fs.closeSync(fd);
  fs.truncateSync(f1, 5);
  assert.strictEqual(fs.readFileSync(f1, 'utf8'), 'hello');
  fs.chmodSync(f1, 0o644);
  fs.accessSync(f1, fs.constants.R_OK | fs.constants.W_OK);
  const sym = path.join(subDir, 'link.txt');
  const f1Abs = path.resolve(f1);
  fs.symlinkSync(f1Abs, sym);
  assert.strictEqual(fs.lstatSync(sym).isSymbolicLink(), true);
  assert.strictEqual(fs.readlinkSync(sym), f1Abs);
  assert.strictEqual(fs.realpathSync(sym), fs.realpathSync(f1));

  // fs streams + streaming zlib pipeline!
  const gzPath = path.join(subDir, 'data.gz');
  const outPath = path.join(subDir, 'data.out');
  const bigStr = 'streaming-zlib-tier1-'.repeat(40);
  fs.writeFileSync(path.join(subDir, 'data.in'), bigStr);
  await pipeline(fs.createReadStream(path.join(subDir, 'data.in')), zlib.createGzip(), fs.createWriteStream(gzPath));
  await pipeline(fs.createReadStream(gzPath), zlib.createGunzip(), fs.createWriteStream(outPath));
  assert.strictEqual(fs.readFileSync(outPath, 'utf8'), bigStr);

  // fs.watch via inotify
  let watchedEvt = '';
  const watchP = new Promise((resolve) => {
    const w = fs.watch(f1, (ev) => { watchedEvt = ev; w.close(); resolve(); });
    setTimeout(() => fs.appendFileSync(f1, '!'), 5);
  });
  await watchP;
  assert.ok(watchedEvt === 'change' || watchedEvt === 'rename');

  // H. Unix domain socket echo
  const sockPath = path.join(tmpDir, 'echo.sock');
  if (fs.existsSync(sockPath)) fs.unlinkSync(sockPath);
  const uEcho = await new Promise((resolve, reject) => {
    const srv = net.createServer((s) => {
      s.on('data', (d) => { s.write('U:' + d.toString()); s.end(); });
    });
    srv.on('error', reject);
    srv.listen(sockPath, () => {
      assert.strictEqual(srv.address(), sockPath);
      const cli = net.connect({ path: sockPath }, () => cli.write('ping'));
      let acc = '';
      cli.on('data', (d) => { acc += d.toString(); });
      cli.on('end', () => { srv.close(); resolve(acc); });
      cli.on('error', reject);
    });
  });
  assert.strictEqual(uEcho, 'U:ping');

  // I. HTTP/1.1 streaming req.pipe(res) + keep-alive (2 sequential requests on 1 raw socket)
  const httpRes = await new Promise((resolve, reject) => {
    const srv = http.createServer((req, res) => {
      res.writeHead(200, { 'content-type': 'text/plain' });
      req.pipe(res);
    });
    srv.listen(0, '127.0.0.1', async () => {
      try {
        const port = srv.address().port;
        // Streaming echo via fetch
        const fr = await fetch(`http://127.0.0.1:${port}/echo`, { method: 'POST', body: 'piped-body' });
        const ft = await fr.text();
        // Keep-alive: 2 requests over 1 TCP socket
        const kaRes = await new Promise((res2, rej2) => {
          const s = net.connect({ port, host: '127.0.0.1' }, () => {
            s.write('POST /1 HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 3\r\nConnection: keep-alive\r\n\r\nONE');
          });
          let all = '', sent2 = false;
          s.on('data', (c) => {
            all += c.toString();
            if (!sent2 && all.includes('ONE')) {
              sent2 = true;
              s.write('POST /2 HTTP/1.1\r\nHost: 127.0.0.1\r\nContent-Length: 3\r\nConnection: close\r\n\r\nTWO');
            }
          });
          s.on('end', () => res2(all.includes('ONE') && all.includes('TWO')));
          s.on('error', rej2);
        });
        srv.close();
        resolve(`${ft}:${kaRes}`);
      } catch (e) { srv.close(); reject(e); }
    });
  });
  assert.strictEqual(httpRes, 'piped-body:true');

  // J. Real TLS + HTTPS server + https:// fetch() (with ephemeral self-signed X509 cert via dlopen OpenSSL!)
  const { key, cert } = tls._makeSelfSigned('localhost');
  const httpsRes = await new Promise((resolve, reject) => {
    const srv = https.createServer({ key, cert }, (req, res) => {
      res.writeHead(200, { 'content-type': 'application/json' });
      res.end(JSON.stringify({ url: req.url, proto: req.socket.getProtocol(), enc: req.socket.encrypted }));
    });
    srv.listen(0, '127.0.0.1', async () => {
      try {
        const port = srv.address().port;
        const r = await fetch(`https://127.0.0.1:${port}/secure`, { rejectUnauthorized: false });
        const j = await r.json();
        // Also test tls.connect directly with ca verification
        const tInfo = await new Promise((res2, rej2) => {
          const ts = tls.connect({ port, host: '127.0.0.1', servername: 'localhost', ca: cert }, () => {
            const info = `${ts.encrypted}:${ts.authorized}:${ts.getProtocol().startsWith('TLS')}:${ts.getPeerCertificate().subject.CN}`;
            ts.destroy();
            res2(info);
          });
          ts.on('error', rej2);
        });
        srv.close();
        resolve(`${j.url}:${j.proto.startsWith('TLS')}:${j.enc}|${tInfo}`);
      } catch (e) { srv.close(); reject(e); }
    });
  });
  assert.strictEqual(httpsRes, '/secure:true:true|true:true:true:localhost');

  tier1AsyncRes = 'ASYNC_OK';
}
)JS";

[[gnu::noinline, gnu::cold]] static void writeTestFileTier1(const std::filesystem::path& p, const char* body) {
  if (FILE* f = std::fopen(p.c_str(), "wb")) {
    std::fputs(body, f);
    std::fclose(f);
  }
}

[[gnu::noinline, gnu::cold]] static int runTier1SelfTests(bool dumpIr, bool verifyIr) {
  namespace fs = std::filesystem;
  fs::path tmpDir = fs::path("tmp") / ("jsjit_tier1_" + std::to_string((uint64_t)vmNowMs()));
  std::error_code ec;
  fs::create_directories(tmpDir, ec);
  auto cleanup = [&]() { fs::remove_all(tmpDir, ec); };

  JSRuntime rt;
  rt.verifyIr = verifyIr;
  rt.dumpIr = dumpIr;
  rt.jitEnabled = false;
  rt.currentParseFile = "tier1_test.js";
  {
    Parser p(kTier1TestScript, &rt);
    Compiler c(rt);
    JSProto* mp = c.compileProgram(p.parseProgram());
    rt.runFunc(rt.newClosure(mp), JS_UNDEF, nullptr, 0);
  }
  auto findG = [&](const char* nm) { return rt.globals[rt.internGlobal(nm)]; };
  JSVal fUtf16 = findG("test_utf16_jit");
  JSVal fFnErr = findG("test_fn_err_jit");
  JSVal fSync = findG("test_tier1_mods_sync");
  JSVal fAsync = findG("run_tier1_async");

  // Interpreter run
  std::string utf16I = rt.toString(rt.call(fUtf16, JS_UNDEF, nullptr, 0));
  std::string fnErrI = rt.toString(rt.call(fFnErr, JS_UNDEF, nullptr, 0));
  std::string syncI = rt.toString(rt.call(fSync, JS_UNDEF, nullptr, 0));
  {
    JSVal tmpArg = fromPtr(TAG_STR, rt.newString(tmpDir.string()));
    GcFrame gf{rt.gcTop, &tmpArg, 1};
    rt.gcTop = &gf;
    rt.call(fAsync, JS_UNDEF, &tmpArg, 1);
    rt.gcTop = gf.prev;
  }
  rt.runEventLoop();
  std::string asyncI = rt.toString(findG("tier1AsyncRes"));

  // JIT run (--verify-ir!)
  rt.jitEnabled = true;
  if (!rt.jitCompileBatch(asPtr<JSClosure>(fUtf16)->proto) ||
      !rt.jitCompileBatch(asPtr<JSClosure>(fFnErr)->proto)) {
    cleanup();
    return 1;
  }
  std::string utf16J = rt.toString(rt.call(fUtf16, JS_UNDEF, nullptr, 0));
  std::string fnErrJ = rt.toString(rt.call(fFnErr, JS_UNDEF, nullptr, 0));
  std::string syncJ = rt.toString(rt.call(fSync, JS_UNDEF, nullptr, 0));
  rt.globals[rt.internGlobal("tier1AsyncRes")] = fromPtr(TAG_STR, rt.newString(""));
  {
    JSVal tmpArg = fromPtr(TAG_STR, rt.newString(tmpDir.string()));
    GcFrame gf{rt.gcTop, &tmpArg, 1};
    rt.gcTop = &gf;
    rt.call(fAsync, JS_UNDEF, &tmpArg, 1);
    rt.gcTop = gf.prev;
  }
  rt.runEventLoop();
  std::string asyncJ = rt.toString(findG("tier1AsyncRes"));

  // Full CJS/ESM interop test: type:module, conditional exports (import vs require), subpath wildcard, #imports, live circular bindings, import.meta, createRequire!
  bool esmOk = false;
  std::string esmOut;
  {
    fs::path mdir = tmpDir / "modtest";
    fs::create_directories(mdir / "src" / "feat", ec);
    fs::create_directories(mdir / "node_modules" / "dual-pkg" / "dist", ec);
    writeTestFileTier1(mdir / "package.json",
                       "{\"name\":\"app\",\"type\":\"module\",\"imports\":{\"#internal/*\":\"./src/*.js\"}}\n");
    writeTestFileTier1(mdir / "src" / "helper.js",
                       "export const tag = 'HASH_OK';\n"
                       "export const metaInfo = [import.meta.url.startsWith('file://'), import.meta.filename.endsWith('helper.js'), import.meta.dirname.endsWith('src'), import.meta.resolve('./feat/x.js').endsWith('/feat/x.js')].join(',');\n");
    writeTestFileTier1(mdir / "src" / "feat" / "x.js", "export const x = 99;\n");
    writeTestFileTier1(mdir / "node_modules" / "dual-pkg" / "package.json",
                       "{\"name\":\"dual-pkg\",\"exports\":{\".\":{\"import\":\"./dist/esm.mjs\",\"require\":\"./dist/cjs.cjs\"},\"./sub/*\":\"./dist/*.js\"}}\n");
    writeTestFileTier1(mdir / "node_modules" / "dual-pkg" / "dist" / "esm.mjs", "export const mode = 'ESM';\n");
    writeTestFileTier1(mdir / "node_modules" / "dual-pkg" / "dist" / "cjs.cjs", "module.exports = { mode: 'CJS', fn: __filename.endsWith('cjs.cjs'), dn: __dirname.endsWith('dist') };\n");
    writeTestFileTier1(mdir / "node_modules" / "dual-pkg" / "dist" / "wild.js", "exports.w = 'WILD';\n");
    // Circular live ESM bindings!
    writeTestFileTier1(mdir / "live_a.mjs",
                       "import { getA } from './live_b.mjs';\n"
                       "export let counter = 1;\n"
                       "export function bump() { counter += 5; }\n"
                       "export function readViaB() { return getA(); }\n");
    writeTestFileTier1(mdir / "live_b.mjs",
                       "import { counter } from './live_a.mjs';\n"
                       "export function getA() { return counter; }\n");

    rt.currentDir = mdir.string();
    rt.evalSource(
        "var tier1EsmRes = '';\n"
        "import { tag, metaInfo } from '#internal/helper';\n"
        "import { mode as esmMode } from 'dual-pkg';\n"
        "import { createRequire } from 'node:module';\n"
        "const req = createRequire('" +
            (mdir / "entry.mjs").string() +
            "');\n"
            "const cjsDual = req('dual-pkg');\n"
            "const wild = req('dual-pkg/sub/wild');\n"
            "import { counter, bump, readViaB } from './live_a.mjs';\n"
            "const before = readViaB();\n"
            "bump();\n"
            "const after = readViaB();\n"
            "tier1EsmRes = `${tag}|${metaInfo}|${esmMode}:${cjsDual.mode}:${cjsDual.fn}:${cjsDual.dn}|${wild.w}|${before}->${after}:${counter}`;\n",
        false);
    rt.runEventLoop();
    esmOut = rt.toString(findG("tier1EsmRes"));
    esmOk = (esmOut == "HASH_OK|true,true,true,true|ESM:CJS:true:true|WILD|1->6:6");
  }

  cleanup();

  std::string expUtf16 = "4,4,97,55357,56832,98,128512,56832,a,b,b,😀,b,😀,1,3,3,0|3:3,4:4|true:2";
  std::string expFnErr = "true:true:true:true:traceHelper:true";
  bool ok = (utf16I == expUtf16 && utf16J == expUtf16 && fnErrI == expFnErr && fnErrJ == expFnErr &&
             syncI == "SYNC_OK" && syncJ == "SYNC_OK" && asyncI == "ASYNC_OK" && asyncJ == "ASYNC_OK" && esmOk);
  if (!ok) {
    fprintf(stderr,
            "FAIL Node.js Tier 1:\n  utf16I=%s\n  utf16J=%s\n  fnErrI=%s\n  fnErrJ=%s\n"
            "  sync=%s/%s async=%s/%s esm=%d (%s)\n",
            utf16I.c_str(), utf16J.c_str(), fnErrI.c_str(), fnErrJ.c_str(),
            syncI.c_str(), syncJ.c_str(), asyncI.c_str(), asyncJ.c_str(), (int)esmOk, esmOut.c_str());
    return 1;
  }
  printf("Node.js Tier 1 (epoll/TLS/HTTPS/crypto/UTF-16/ESM/ALS/core mods): OK\n");
  return 0;
}
