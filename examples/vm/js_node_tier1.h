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

inline bool isAsciiView(std::string_view s) {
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

inline u32 utf16LenOfUtf8(std::string_view s) { return (u32)vmUtf16Len(s); }

inline u32 strUtf16Len(const JSString* s) {
  return (s->flags & STR_ASCII) ? s->len : utf16LenOfUtf8(strView(s));
}

// The unit at a place in UTF-16 units, `next` becomes the one behind it; -1 behind the end
inline int32_t utf16UnitAt(std::string_view s, VmUtf16Pos at, VmUtf16Pos* next = nullptr) {
  if (at.byte >= s.size())
    return -1;
  size_t i = at.byte;
  const uint32_t cp = vmTakeChar(s, i);
  if (next)
    *next = cp > 0xffff && !at.low ? VmUtf16Pos{at.byte, true} : VmUtf16Pos{i, false};
  return (int32_t)(cp <= 0xffff ? cp : at.low ? 0xdc00 + (cp & 0x3ff) : 0xd800 + ((cp - 0x10000) >> 10));
}

inline int32_t utf16CharCodeAt(std::string_view s, int64_t target) {
  return target < 0 ? -1 : utf16UnitAt(s, vmUtf16ToByte(s, (size_t)target));
}

inline std::string utf16UnitToStr(int32_t cu) {
  std::string out;
  if (cu >= 0)
    utf8::append(out, (uint32_t)cu);
  return out;
}

inline std::string utf16SliceStr(std::string_view s, int64_t st, int64_t en) {
  return en <= st ? std::string() : utf8::slice_units(s, (size_t)st, (size_t)en);
}

// Order of two texts by UTF-16 units: that of the bytes, but characters beyond U+FFFF come before U+E000 to U+FFFF
inline int utf16Compare(std::string_view a, std::string_view b) {
  const size_t n = std::min(a.size(), b.size()), i = utf8::same_prefix(a.data(), b.data(), n);
  if (i == n)
    return a.size() < b.size() ? -1 : a.size() > b.size();
  const int x = (uint8_t)a[i], y = (uint8_t)b[i];
  return std::max(x, y) >= 0xf0 && std::min(x, y) >= 0x80 ? utf8::compare_units(a.data(), a.size(), b.data(), b.size()) : x - y;
}

// Does `sub` stand at this place?
inline bool utf16HasAt(std::string_view s, VmUtf16Pos at, std::string_view sub) {
  if (!at.low && !vmEndsWithHigh(sub))
    return s.size() - at.byte >= sub.size() && std::memcmp(s.data() + at.byte, sub.data(), sub.size()) == 0;
  for (VmUtf16Pos q; q.byte < sub.size();)
    if (utf16UnitAt(sub, q, &q) != utf16UnitAt(s, at, &at))
      return false;
  return true;
}

bool utf16Find(std::string_view s, std::string_view sub, VmUtf16Pos from, bool back, VmUtf16Pos& at);

// --- Function.prototype.toString & Error.captureStackTrace / Error.prepareStackTrace ---

inline JSVal natFnToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_FUNC))
    rt->throwTypeError("Function.prototype.toString requires that 'this' be a Function");
  return fnText(rt, asPtr<JSClosure>(th));
}

inline JSVal natCallSiteGetProp(JSRuntime* rt, JSVal th, const char* key) {
  return rt->getProp(th, rt->internProp(key));
}
template <int K>
JSVal natCallSiteField(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  static const char* const kFields[] = {"_fn", "_file", "_line", "_col", "_ctor", "_async"};
  return natCallSiteGetProp(rt, th, kFields[K]);
}
inline JSVal natCallSiteGetNull(JSRuntime*, JSVal, const JSVal*, u32) { return JS_NULL; }
inline JSVal natCallSiteFalse(JSRuntime*, JSVal, const JSVal*, u32) { return JS_FALSE; }
JSVal natCallSiteToString(JSRuntime* rt, JSVal th, const JSVal*, u32);

// Scripts and functions without a name show only their place, as in V8
inline bool hasFrameName(const JSProto* p) {
  return p && !p->name.empty() && p->name != "<main>" && p->name != "__main__" && p->name != "<anon>" && p->name != "<arrow>";
}
JSVal makeCallSiteObj(JSRuntime* rt, const JSRuntime::PlacedFrame& f);

[[gnu::noinline, gnu::cold]] void captureErrorStackTier1(JSRuntime* rt, JSObject* target, JSVal ctorOpt);

inline JSVal natErrorCaptureStackTrace(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isTag(a[0], TAG_OBJ))
    rt->throwTypeError("Error.captureStackTrace target must be an object");
  captureErrorStackTier1(rt, asPtr<JSObject>(a[0]), n > 1 ? a[1] : JS_UNDEF);
  return JS_UNDEF;
}

// --- Live Export Getter Intrinsic ---

inline JSVal natDefineLiveExport(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

  void load();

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

inline volatile sig_atomic_t gTier1SigWriteFd = -1;
inline void tier1SignalHandler(int sig) {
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
inline void closeFsWatchVnode(Tier1FsWatch& w) {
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

  void watchFd(int fd, uint32_t events = EPOLLIN);

  void unwatchFd(int fd) {
    if (fd < 0)
      return;
    if (epollFd >= 0 && watchedFds.erase(fd))
      ::epoll_ctl(epollFd, EPOLL_CTL_DEL, fd, nullptr);
  }
#endif

  bool ensureSigPipe();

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

  void cleanup();

  ~Tier1State() { cleanup(); }
};

inline Tier1State& getTier1(JSRuntime* rt) {
  if (!rt->tier1)
    rt->tier1 = new Tier1State();
  return *rt->tier1;
}

inline void JSRuntime::cleanupTier1() {
  if (tier1) {
    delete tier1;
    tier1 = nullptr;
  }
}

// --- Signal Name <-> Number Mapping ---

int sigNameToNum(std::string_view s);

inline const char* sigNumToName(int sig) {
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

void syncSignalHook(JSRuntime* rt, int sig, int delta);

inline JSVal natProcOn(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal r = natEeOn(rt, th, a, n);
  if (n >= 2 && isTag(a[0], TAG_STR))
    syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), 1);
  return r;
}
inline JSVal natProcOnce(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal r = natEeOnce(rt, th, a, n);
  if (n >= 2 && isTag(a[0], TAG_STR))
    syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), 1);
  return r;
}
inline JSVal natProcOff(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  u32 before = (n >= 1) ? (u32)toNumber(natEeListenerCount(rt, th, a, 1)) : 0;
  JSVal r = natEeOff(rt, th, a, n);
  u32 after = (n >= 1) ? (u32)toNumber(natEeListenerCount(rt, th, a, 1)) : 0;
  if (n >= 1 && isTag(a[0], TAG_STR) && after < before)
    syncSignalHook(rt, sigNameToNum(strView(asPtr<JSString>(a[0]))), -(int)(before - after));
  return r;
}
JSVal natProcRemoveAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);
JSVal natProcKill(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Timers with ref() / unref() / hasRef() / refresh() + setImmediate ---

inline JSVal natTimerRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ)) {
    u32 id = (u32)toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id")));
    for (auto& tm : rt->timers)
      if (tm.id == id)
        tm.refed = true;
    rt->setObjProp(asPtr<JSObject>(th), rt->internProp("_refed"), JS_TRUE);
  }
  return th;
}
inline JSVal natTimerUnref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ)) {
    u32 id = (u32)toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id")));
    for (auto& tm : rt->timers)
      if (tm.id == id)
        tm.refed = false;
    rt->setObjProp(asPtr<JSObject>(th), rt->internProp("_refed"), JS_FALSE);
  }
  return th;
}
inline JSVal natTimerHasRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    return JS_FALSE;
  return isTruthy(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_refed"))) ? JS_TRUE : JS_FALSE;
}
JSVal natTimerRefresh(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natTimerToPrim(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (!isTag(th, TAG_OBJ))
    return fromNum(0.0);
  return rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_id"));
}

JSVal makeTimerHandleObj(JSRuntime* rt, u32 id);

JSVal natSetImmediate(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Async epoll Event Loop ---

// --- Native Tier 1 Bridges (Unix sockets, epoll, DNS, TTY, fs, util.types, ALS) ---

JSVal natUnixListen(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natUnixAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natUnixConnect(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natEpollWatchFd(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n > 0)
    getTier1(rt).watchFd(toInt32(a[0]), EPOLLIN);
  return JS_UNDEF;
}
inline JSVal natEpollUnwatchFd(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n > 0)
    getTier1(rt).unwatchFd(toInt32(a[0]));
  return JS_UNDEF;
}

// Stdin control
inline JSVal natStdinStart(JSRuntime* rt, JSVal, const JSVal*, u32) {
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
inline JSVal natStdinStop(JSRuntime* rt, JSVal, const JSVal*, u32) {
  Tier1State& t = getTier1(rt);
  t.stdinWatched = false;
  t.stdinRefed = false;
  t.unwatchFd(STDIN_FILENO);
  return JS_UNDEF;
}
inline JSVal natStdinSetRef(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  getTier1(rt).stdinRefed = (n > 0 && isTruthy(a[0]));
  return JS_UNDEF;
}

JSVal natDnsLookupSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natDnsReverseSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// TTY natives
inline JSVal natTtyIsatty(JSRuntime*, JSVal, const JSVal* a, u32 n) {
  if (n == 0 || !isNum(a[0]))
    return JS_FALSE;
  int fd = toInt32(a[0]);
  return (fd >= 0 && ::isatty(fd) == 1) ? JS_TRUE : JS_FALSE;
}
JSVal natTtyWinSize(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// AsyncLocalStorage context accessors
inline JSVal natAlsGetCtx(JSRuntime* rt, JSVal, const JSVal*, u32) { return rt->alsContext; }
inline JSVal natAlsSetCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  JSVal prev = rt->alsContext;
  rt->alsContext = n > 0 ? a[0] : JS_UNDEF;
  return prev;
}

JSVal natUtilTypeCheck(JSRuntime*, JSVal, const JSVal* a, u32 n);

// --- Node.js fs Tier 1 Extensions (fd ops, symlinks, realpath, lstat, mkdtemp, access, chmod, truncate, inotify watch) ---

JSVal makeStatObjFromStruct(JSRuntime* rt, const struct stat& st);

const char* fsErrnoToCode(int e);

[[noreturn]] inline void throwFsErrno(JSRuntime* rt, const char* syscall, const std::string& p, int e) {
  const char* code = fsErrnoToCode(e);
  JSVal err = rt->newErrorObj("Error", std::string(code) + ": " + std::strerror(e) + ", " + syscall + " '" + p + "'");
  rt->setObjProp(asPtr<JSObject>(err), rt->internProp("code"), fromPtr(TAG_STR, rt->newString(code)));
  rt->setObjProp(asPtr<JSObject>(err), rt->internProp("errno"), fromNum((double)-e));
  rt->setObjProp(asPtr<JSObject>(err), rt->internProp("syscall"), fromPtr(TAG_STR, rt->newString(syscall)));
  rt->throwVal(err);
}

int parseFsOpenFlags(JSRuntime* rt, JSVal v);

inline JSVal natFsOpenSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

inline JSVal natFsCloseSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.closeSync requires a fd");
  int fd = toInt32(a[0]);
  if (::close(fd) != 0)
    throwFsErrno(rt, "close", std::to_string(fd), errno);
  return JS_UNDEF;
}

JSVal natFsReadSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natFsWriteSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natFsFstatSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.fstatSync requires a fd");
  int fd = toInt32(a[0]);
  struct stat st{};
  if (::fstat(fd, &st) != 0)
    throwFsErrno(rt, "fstat", std::to_string(fd), errno);
  return makeStatObjFromStruct(rt, st);
}

inline JSVal natFsFsyncSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.fsyncSync requires a fd");
  int fd = toInt32(a[0]);
  if (::fsync(fd) != 0)
    throwFsErrno(rt, "fsync", std::to_string(fd), errno);
  return JS_UNDEF;
}

inline JSVal natFsLstatSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.lstatSync requires a path");
  std::string p = rt->toString(a[0]);
  struct stat st{};
  if (::lstat(p.c_str(), &st) != 0)
    throwFsErrno(rt, "lstat", p, errno);
  return makeStatObjFromStruct(rt, st);
}

inline JSVal natFsRealpathSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

inline JSVal natFsSymlinkSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.symlinkSync requires target and path");
  std::string target = rt->toString(a[0]), path = rt->toString(a[1]);
  if (::symlink(target.c_str(), path.c_str()) != 0)
    throwFsErrno(rt, "symlink", path, errno);
  return JS_UNDEF;
}

inline JSVal natFsReadlinkSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.readlinkSync requires a path");
  std::string p = rt->toString(a[0]);
  std::vector<char> buf(4096);
  ssize_t nr = ::readlink(p.c_str(), buf.data(), buf.size() - 1);
  if (nr < 0)
    throwFsErrno(rt, "readlink", p, errno);
  return fromPtr(TAG_STR, rt->newString(std::string_view(buf.data(), (size_t)nr)));
}

inline JSVal natFsMkdtempSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.mkdtempSync requires a prefix");
  std::string tmpl = rt->toString(a[0]) + "XXXXXX";
  std::vector<char> buf(tmpl.begin(), tmpl.end());
  buf.push_back('\0');
  if (!::mkdtemp(buf.data()))
    throwFsErrno(rt, "mkdtemp", tmpl, errno);
  return fromPtr(TAG_STR, rt->newString(buf.data()));
}

inline JSVal natFsAccessSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.accessSync requires a path");
  std::string p = rt->toString(a[0]);
  int mode = (n > 1 && isNum(a[1])) ? toInt32(a[1]) : F_OK;
  if (::access(p.c_str(), mode) != 0)
    throwFsErrno(rt, "access", p, errno);
  return JS_UNDEF;
}

inline JSVal natFsChmodSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n < 2)
    rt->throwTypeError("fs.chmodSync requires path and mode");
  std::string p = rt->toString(a[0]);
  mode_t mode = (mode_t)toInt32(a[1]);
  if (::chmod(p.c_str(), mode) != 0)
    throwFsErrno(rt, "chmod", p, errno);
  return JS_UNDEF;
}

inline JSVal natFsTruncateSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (n == 0)
    rt->throwTypeError("fs.truncateSync requires a path");
  std::string p = rt->toString(a[0]);
  off_t len = (n > 1 && isNum(a[1])) ? (off_t)toNumber(a[1]) : 0;
  if (::truncate(p.c_str(), len) != 0)
    throwFsErrno(rt, "truncate", p, errno);
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal natFsCpSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] bool globMatchSegment(std::string_view pat, std::string_view str);

[[gnu::noinline, gnu::cold]] std::vector<std::string> globSplitPath(std::string_view s);

[[gnu::noinline, gnu::cold]] bool globMatchPath(const std::vector<std::string>& pSegs, size_t pi,
                                                       const std::vector<std::string>& sSegs, size_t si);

[[gnu::noinline, gnu::cold]] void globExpandBraces(const std::string& pat, std::vector<std::string>& out);

[[gnu::noinline, gnu::cold]] JSVal natFsGlobSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natFsWatchClose(JSRuntime* rt, JSVal th, const JSVal*, u32);
inline JSVal natFsWatchRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ) && rt->tier1) {
    int id = toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_wid")));
    for (auto& w : rt->tier1->fsWatches)
      if (w.id == id && !w.closed)
        w.refed = true;
  }
  return th;
}
inline JSVal natFsWatchUnref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  if (isTag(th, TAG_OBJ) && rt->tier1) {
    int id = toInt32(rt->getObjProp(asPtr<JSObject>(th), rt->internProp("_wid")));
    for (auto& w : rt->tier1->fsWatches)
      if (w.id == id && !w.closed)
        w.refed = false;
  }
  return th;
}

JSVal natFsWatch(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Modern node:crypto Natives via dlopen(libcrypto.so.3) ---

const OpenSSLBridge::EVP_CIPHER* lookupEvpCipher(OpenSSLBridge& ssl, std::string_view algRaw, bool& isAead);

const OpenSSLBridge::EVP_MD* lookupEvpMd(OpenSSLBridge& ssl, std::string_view algRaw);

inline std::vector<uint8_t> jsValToBytes(JSRuntime* rt, JSVal v, std::string_view enc = "utf8") {
  const uint8_t* ptr = nullptr;
  size_t len = 0;
  if (extractByteView(v, ptr, len))
    return std::vector<uint8_t>(ptr, ptr + len);
  return decodeBytes(rt->toString(v), enc.empty() ? "utf8" : enc);
}

JSVal natCipherUpdate(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natCipherFinal(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natCipherSetAAD(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

inline JSVal natCipherGetAuthTag(JSRuntime* rt, JSVal th, const JSVal*, u32) {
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

inline JSVal natCipherSetAuthTag(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it == map.end() || it->second.isEnc || it->second.finalized || n == 0)
    rt->throwVal(rt->newErrorObj("Error", "Attempting to set auth tag in unsupported state"));
  it->second.authTag = jsValToBytes(rt, a[0]);
  it->second.tagSet = true;
  return th;
}

inline JSVal natCipherSetAutoPadding(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  auto& ssl = OpenSSLBridge::get();
  u32 cid = (u32)toInt32(rt->getProp(th, rt->internProp("_cid")));
  auto& map = getTier1(rt).ciphers;
  auto it = map.find(cid);
  if (it != map.end() && it->second.ctx)
    ssl.pEVP_CIPHER_CTX_set_padding(it->second.ctx, (n == 0 || isTruthy(a[0])) ? 1 : 0);
  return th;
}

JSVal createCipherImpl(JSRuntime* rt, const JSVal* a, u32 n, bool isEnc);

inline JSVal natCryptoCreateCipheriv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return createCipherImpl(rt, a, n, true); }
inline JSVal natCryptoCreateDecipheriv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) { return createCipherImpl(rt, a, n, false); }

JSVal natCryptoPbkdf2Sync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natCryptoPbkdf2(JSRuntime* rt, JSVal th, const JSVal* a, u32 n);

JSVal natCryptoScryptSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natCryptoTimingSafeEqual(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline std::string bioToString(OpenSSLBridge& ssl, OpenSSLBridge::BIO* bio) {
  char* data = nullptr;
  long len = ssl.pBIO_ctrl(bio, OpenSSLBridge::kBioCtrlInfo, 0, &data);
  return (data && len > 0) ? std::string(data, (size_t)len) : std::string();
}

JSVal natCryptoGenerateKeyPairSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline std::string extractPemArg(JSRuntime* rt, JSVal v) {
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

JSVal natCryptoSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natCryptoVerify(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Web Crypto API (crypto.subtle) Native Backend (vm_crypto.h + OpenSSLBridge) ---

[[gnu::noinline, gnu::cold]] std::vector<uint8_t> vmHashSha384(const uint8_t* data, size_t len);

[[gnu::noinline, gnu::cold]] std::vector<uint8_t> subtleComputeHash(std::string_view hashName,
                                                                           const uint8_t* data, size_t len, bool& ok);

[[gnu::noinline, gnu::cold]] std::vector<uint8_t> subtleComputeHmac(std::string_view hashName,
                                                                           const uint8_t* key, size_t keyLen,
                                                                           const uint8_t* msg, size_t msgLen,
                                                                           bool& ok);

inline JSVal makeAbFromVec(JSRuntime* rt, const std::vector<uint8_t>& v) {
  JSObject* ab = rt->newArrayBuffer((u32)v.size());
  if (!v.empty())
    memcpy(asNative<JSArrayBuffer, NK_ARRAYBUFFER>(ab)->data, v.data(), v.size());
  return fromPtr(TAG_OBJ, ab);
}

[[gnu::noinline, gnu::cold]] JSVal natCryptoHash(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natCryptoHkdfSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline std::vector<uint8_t> subtleBytesArg(JSRuntime* rt, JSVal v) {
  const uint8_t* p = nullptr;
  size_t len = 0;
  if (extractByteView(v, p, len))
    return std::vector<uint8_t>(p, p + len);
  rt->throwTypeError("Expected an ArrayBuffer or ArrayBufferView");
}

void derPushLen(std::vector<uint8_t>& dst, size_t len);
inline std::vector<uint8_t> derWrap(uint8_t tag, const uint8_t* data, size_t len) {
  std::vector<uint8_t> out;
  out.push_back(tag);
  derPushLen(out, len);
  out.insert(out.end(), data, data + len);
  return out;
}
std::vector<uint8_t> derIntFromUnsigned(const std::vector<uint8_t>& raw);
bool derReadTlv(const uint8_t* p, size_t len, size_t& pos, uint8_t& tag, const uint8_t*& val, size_t& vlen);
inline bool derReadUnsignedInt(const uint8_t* p, size_t len, size_t& pos, std::vector<uint8_t>& out) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleDigest(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSubtleGenKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSubtleImportKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSubtleExportKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSubtleSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSubtleVerify(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal subtleAesCrypt(JSRuntime* rt, const JSVal* a, u32 n, bool isEnc);

[[gnu::noinline, gnu::cold]] JSVal natSubtleEncrypt(JSRuntime* rt, JSVal, const JSVal* a, u32 n);
[[gnu::noinline, gnu::cold]] JSVal natSubtleDecrypt(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSubtleDeriveBits(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Native TLS Socket Bridge via dlopen(libssl.so.3) ---

bool addCaPemToCtx(OpenSSLBridge& ssl, OpenSSLBridge::SSL_CTX* ctx, const std::string& caPem);

JSVal natTlsCreateClient(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsCreateServerCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsHandshake(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsRead(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsWrite(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsInfo(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natTlsClose(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline JSVal natTlsCloseCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsMakeSelfSigned(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

// --- Full CJS / ESM Module Resolver & Loader (package.json type:module, conditional exports, #imports, import.meta) ---

JSVal parsePkgJsonFile(JSRuntime* rt, const std::filesystem::path& pkgJson);

std::string resolveConditionalTarget(JSRuntime* rt, JSVal v, bool isImport);

std::string matchPatternMap(JSRuntime* rt, JSObject* mapObj, std::string_view key, bool isImport);

bool isNearestPkgEsm(JSRuntime* rt, const std::filesystem::path& filePath);

inline std::string filePathToUrl(const std::string& absPath) {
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

JSVal natImportMetaResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal makeImportMetaObj(JSRuntime* rt, const std::string& absPath, const std::string& modDir);

[[gnu::noinline, gnu::cold]] std::string tryResolveFileTier1(const std::filesystem::path& base);

[[gnu::noinline, gnu::cold]] std::string tryResolvePkgDirTier1(JSRuntime* rt, const std::filesystem::path& dir,
                                                                      std::string_view subKey, bool isImport);

inline JSVal natEsmImport(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  if (!rt->enableNodeHostAPIs)
    rt->throwVal(rt->newErrorObj("Error", "Host module loading is disabled"));
  if (n == 0)
    rt->throwTypeError("import requires a module specifier");
  return rt->loadModuleTier1(rt->toString(a[0]), nullptr, true);
}

JSVal natCreateRequireBound(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natCreateRequireResolveBound(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

JSVal natModuleCreateRequire(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline const char* kTier1BuiltinModuleNames[] = {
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

inline JSVal natModuleIsBuiltin(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

inline const char* kTier1NetHttpTlsBootstrapJs = R"JS(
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
inline const char* kTier1CoreModsBootstrapJs = R"JS(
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

JSVal getTlsNativeBridge(JSRuntime* rt);

JSVal getTier1NativeBridge(JSRuntime* rt);

void ensureTier1CoreBundle(JSRuntime* rt);

void attachCryptoTier1Exts(JSRuntime* rt);

// --- Web / WinterCG Round 5 Bootstrap (Blob, File, FormData, Compression/DecompressionStream, crypto.subtle) ---
inline const char* kWebRound5BootstrapJs = R"JS(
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

// --- Round 6 Cold Natives: node:dgram (POSIX SOCK_DGRAM + epoll) & node:vm ---

[[gnu::noinline, gnu::cold]] JSVal makeUdpAddrObj(JSRuntime* rt, const struct sockaddr_in& sa);

[[gnu::noinline, gnu::cold]] JSVal natUdpCreate(JSRuntime* rt, JSVal, const JSVal*, u32);

[[gnu::noinline, gnu::cold]] JSVal natUdpBind(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natUdpAddress(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natUdpSend(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natUdpRecv(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natUdpClose(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natSetDgramTick(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natVmCompileCheck(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natVmRunInThisContext(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

[[gnu::noinline, gnu::cold]] JSVal natVmRunInContext(JSRuntime* rt, JSVal, const JSVal* a, u32 n);

inline const char* kTier1DgramBootstrapJs = R"JS(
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

inline const char* kTier1VmBootstrapJs = R"JS(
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
inline const char* kWebRound6BootstrapJs = R"JS(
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

void attachFsTier1Exts(JSRuntime* rt);

inline void attachZlibTier1Exts(JSRuntime* rt) {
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

inline JSVal natStdinOn(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  JSVal r = natEeOn(rt, th, a, n);
  if (n >= 2 && isTag(a[0], TAG_STR) && strView(asPtr<JSString>(a[0])) == "data")
    natStdinStart(rt, th, nullptr, 0);
  return r;
}
inline JSVal natStdinResume(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  natStdinStart(rt, th, nullptr, 0);
  return th;
}
inline JSVal natStdinPause(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  natStdinStop(rt, th, nullptr, 0);
  return th;
}
inline JSVal natStdinRef(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal t = JS_TRUE;
  natStdinSetRef(rt, th, &t, 1);
  return th;
}
inline JSVal natStdinUnref(JSRuntime* rt, JSVal th, const JSVal*, u32) {
  JSVal f = JS_FALSE;
  natStdinSetRef(rt, th, &f, 1);
  return th;
}
inline JSVal natStdinPipe(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
  if (n == 0)
    return JS_UNDEF;
  JSVal dest = a[0];
  JSVal fn = rt->evalSource("(function(src, dst) { src.on('data', c => dst.write(c)); src.on('end', () => dst.end()); return dst; })", true);
  JSVal ca[2] = {th, dest};
  return rt->call(fn, JS_UNDEF, ca, 2);
}
JSVal natProcessStdinGetter(JSRuntime* rt, JSVal, const JSVal*, u32);

// --- Comprehensive Tier 1 Self-Test Suite (verified in --interp and --jit --verify-ir!) ---

inline const char* kTier1TestScript = R"JS(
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

[[gnu::noinline, gnu::cold]] void writeTestFileTier1(const std::filesystem::path& p, const char* body);

[[gnu::noinline, gnu::cold]] int runTier1SelfTests(bool dumpIr, bool verifyIr);
