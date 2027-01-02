// rivr - Node.js: event loop, modules, sockets, files and cryptography
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- UTF-16 Code-Unit Helpers (Zero-Overhead ASCII Fast Path, WTF-8 Lone Surrogate Support) ---

// Where `sub` begins and which of its two halves, searched from `from` on or backwards from there
bool utf16Find(std::string_view s, std::string_view sub, VmUtf16Pos from, bool back, VmUtf16Pos& at) {
  if (!vmStartsWithLow(sub) && !vmEndsWithHigh(sub)) {
    const size_t f = back ? vmFindLast(s, sub, from.byte) : vmFind(s, sub, from.byte + from.low);
    at = {f, false};
    return f != s.npos;
  }
  // Halves of characters: they may be found within one of four bytes
  if (!back) {
    for (at = from; at.byte < s.size(); utf16UnitAt(s, at, &at))
      if (utf16HasAt(s, at, sub))
        return true;
    return false;
  }
  for (at = from;;) {
    if (at.byte < s.size() && utf16HasAt(s, at, sub))
      return true;
    if (at.low) {
      at.low = false;
      continue;
    }
    if (at.byte == 0)
      return false;
    at.byte = vmUtf8Start(s, at.byte - 1);
    at.low = (uint8_t)s[at.byte] >= 0xf0;
  }
}

// --- Function.prototype.toString & Error.captureStackTrace / Error.prepareStackTrace ---

JSVal natCallSiteToString(JSRuntime* rt, JSVal th, const JSVal*, u32) {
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

JSVal makeCallSiteObj(JSRuntime* rt, const JSRuntime::PlacedFrame& f) {
  const JSProto* const p = f.proto;
  u32 line = 1, column = 1;
  if (p)
    rt->placeIn(p, f.off, line, column);
  JSObject* o = rt->newObject(0, rt->objProto);
  JSVal ov = fromPtr(TAG_OBJ, o);
  GcFrame gf{rt->gcTop, &ov, 1};
  rt->gcTop = &gf;
  rt->setObjProp(o, rt->internProp("_fn"), hasFrameName(p) ? fromPtr(TAG_STR, rt->newString(p->name)) : JS_NULL);
  rt->setObjProp(o, rt->internProp("_file"),
                 (p && !p->fileName.empty()) ? fromPtr(TAG_STR, rt->newString(p->fileName)) : JS_NULL);
  rt->setObjProp(o, rt->internProp("_line"), fromNum((double)line));
  rt->setObjProp(o, rt->internProp("_col"), fromNum((double)column));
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

[[gnu::noinline, gnu::cold]] void captureErrorStackTier1(JSRuntime* rt, JSObject* target, JSVal ctorOpt) {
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
  std::vector<JSRuntime::PlacedFrame> frames = rt->framesNow(skipProto ? SIZE_MAX : (size_t)limit, skipProto != nullptr);
  if (skipProto) {
    const auto it = std::find_if(frames.begin(), frames.end(), [&](const auto& f) { return f.proto == skipProto; });
    if (it != frames.end())
      frames.erase(frames.begin(), it + 1);
    frames.erase(std::remove_if(frames.begin(), frames.end(), [](const auto& f) { return f.proto && f.proto->isHostScript; }), frames.end());
    frames.resize(std::min(frames.size(), (size_t)limit));
  }

  JSVal targV = fromPtr(TAG_OBJ, target);
  if (isTag(prepFn, TAG_FUNC) && !rt->inPrepStack && rt->stackHas(64 * 1024)) {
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
      rt->setHiddenProp(target, rt->propStack, res);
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
  for (const auto& f : frames) {
    const JSProto* const p = f.proto;
    st += "\n    at ";
    if (!p) {
      st += "<anonymous>";
      continue;
    }
    u32 line = 1, column = 1;
    rt->placeIn(p, f.off, line, column);
    const bool named = hasFrameName(p);
    if (named)
      st += p->name + " (";
    st += p->fileName.empty() ? "<anonymous>" : p->fileName;
    st += ':' + std::to_string(line) + ':' + std::to_string(column);
    if (named)
      st += ')';
  }
  if (frames.empty())
    st += "\n    at <main>";
  rt->setHiddenProp(target, rt->propStack, fromPtr(TAG_STR, rt->newString(st)));
}

bool JSRuntime::errorPlace(JSVal error, std::string& url, u32& line, u32& column) {
  if (const ThrowPlace& t = throwPlace; error == placedVal && (t.proto || t.line)) {
    url = t.proto ? t.proto->fileName : t.url;
    line = t.line;
    column = t.column;
    if (t.proto)
      placeIn(t.proto, t.off, line, column);
    return true;
  }
  if (!isTag(error, TAG_OBJ))
    return false;
  const JSVal stack = getObjProp(asPtr<JSObject>(error), propStack);
  if (!isTag(stack, TAG_STR))
    return false;
  // "at url:line:column" or "at name (url:line:column)"
  std::string_view s = strView(asPtr<JSString>(stack));
  const size_t at = s.find("\n    at ");
  if (at == s.npos)
    return false;
  s = s.substr(at + 8);
  s = s.substr(0, s.find('\n'));
  if (!s.empty() && s.back() == ')')
    s = s.substr(0, s.size() - 1);
  u32 n[2] = {0, 0};
  for (u32& v : n) {
    const size_t colon = s.rfind(':');
    if (colon == s.npos || std::from_chars(s.data() + colon + 1, s.data() + s.size(), v).ptr != s.data() + s.size())
      return false;
    s = s.substr(0, colon);
  }
  const size_t open = s.find(" (");
  url = s.substr(open == s.npos ? 0 : open + 2);
  line = n[1];
  column = n[0];
  return true;
}

// --- OpenSSL 3 Dynamic Bridge (libcrypto.so.3 / libssl.so.3 via dlopen) ---

void OpenSSLBridge::load() {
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

// --- Per-Runtime Tier 1 State (epoll, signals, inotify, TLS/cipher handles, cached modules) ---

#if !(defined(__APPLE__))
void Tier1State::watchFd(int fd, uint32_t events) {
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

#endif

bool Tier1State::ensureSigPipe() {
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

void Tier1State::cleanup() {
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

// --- Signal Name <-> Number Mapping ---

int sigNameToNum(std::string_view s) {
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

void syncSignalHook(JSRuntime* rt, int sig, int delta) {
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

JSVal natProcRemoveAll(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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

JSVal natProcKill(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTimerRefresh(JSRuntime* rt, JSVal th, const JSVal*, u32) {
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

JSVal makeTimerHandleObj(JSRuntime* rt, u32 id) {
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

JSVal natSetImmediate(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  const JSVal cb = n ? rt->asFunc(a[0]) : JS_UNDEF;
  if (cb == JS_UNDEF)
    rt->throwTypeError("setImmediate requires a callback function");
  JSTimer tm;
  tm.id = rt->nextTimerId++;
  tm.seq = rt->nextTimerSeq++;
  tm.delayMs = 0.0;
  tm.fireAtMs = vmNowMs();
  tm.fn = cb;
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

JSVal natUnixListen(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natUnixAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natUnixConnect(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

// DNS native bridge (POSIX getaddrinfo / getnameinfo)
JSVal natDnsLookupSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natDnsReverseSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTtyWinSize(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

// util.types exact native checks
JSVal natUtilTypeCheck(JSRuntime*, JSVal, const JSVal* a, u32 n) {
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

JSVal makeStatObjFromStruct(JSRuntime* rt, const struct stat& st) {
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

const char* fsErrnoToCode(int e) {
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

int parseFsOpenFlags(JSRuntime* rt, JSVal v) {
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

JSVal natFsReadSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natFsWriteSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natFsCpSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] bool globMatchSegment(std::string_view pat, std::string_view str) {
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

[[gnu::noinline, gnu::cold]] std::vector<std::string> globSplitPath(std::string_view s) {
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

[[gnu::noinline, gnu::cold]] bool globMatchPath(const std::vector<std::string>& pSegs, size_t pi,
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

[[gnu::noinline, gnu::cold]] void globExpandBraces(const std::string& pat, std::vector<std::string>& out) {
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

[[gnu::noinline, gnu::cold]] JSVal natFsGlobSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natFsWatchClose(JSRuntime* rt, JSVal th, const JSVal*, u32) {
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

JSVal natFsWatch(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

const OpenSSLBridge::EVP_CIPHER* lookupEvpCipher(OpenSSLBridge& ssl, std::string_view algRaw, bool& isAead) {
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

const OpenSSLBridge::EVP_MD* lookupEvpMd(OpenSSLBridge& ssl, std::string_view algRaw) {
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

JSVal natCipherUpdate(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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

JSVal natCipherFinal(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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

JSVal natCipherSetAAD(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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

JSVal createCipherImpl(JSRuntime* rt, const JSVal* a, u32 n, bool isEnc) {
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

JSVal natCryptoPbkdf2Sync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natCryptoPbkdf2(JSRuntime* rt, JSVal th, const JSVal* a, u32 n) {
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
  mt.kind = JOB_CALL_ARGS;
  mt.fn = cb;
  mt.alsSnap = rt->alsContext;
  mt.addArg(err);
  mt.addArg(res);
  rt->enqueueMicrotask(mt);
  return JS_UNDEF;
}

JSVal natCryptoScryptSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natCryptoTimingSafeEqual(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natCryptoGenerateKeyPairSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natCryptoSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natCryptoVerify(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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
[[gnu::noinline, gnu::cold]] std::vector<uint8_t> vmHashSha384(const uint8_t* data, size_t len) {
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

[[gnu::noinline, gnu::cold]] std::vector<uint8_t> subtleComputeHash(std::string_view hashName,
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

[[gnu::noinline, gnu::cold]] std::vector<uint8_t> subtleComputeHmac(std::string_view hashName,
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

[[gnu::noinline, gnu::cold]] JSVal natCryptoHash(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natCryptoHkdfSync(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

// Compact ASN.1 DER helpers for RSA JWK <-> SPKI/PKCS#8 conversion
void derPushLen(std::vector<uint8_t>& dst, size_t len) {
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

std::vector<uint8_t> derIntFromUnsigned(const std::vector<uint8_t>& raw) {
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

bool derReadTlv(const uint8_t* p, size_t len, size_t& pos, uint8_t& tag, const uint8_t*& val, size_t& vlen) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleDigest(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleGenKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleImportKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleExportKey(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleSign(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleVerify(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal subtleAesCrypt(JSRuntime* rt, const JSVal* a, u32 n, bool isEnc) {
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

[[gnu::noinline, gnu::cold]] JSVal natSubtleEncrypt(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return subtleAesCrypt(rt, a, n, true);
}

[[gnu::noinline, gnu::cold]] JSVal natSubtleDecrypt(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  return subtleAesCrypt(rt, a, n, false);
}

[[gnu::noinline, gnu::cold]] JSVal natSubtleDeriveBits(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

bool addCaPemToCtx(OpenSSLBridge& ssl, OpenSSLBridge::SSL_CTX* ctx, const std::string& caPem) {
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

JSVal natTlsCreateClient(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsCreateServerCtx(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsAccept(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsHandshake(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsRead(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsWrite(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsInfo(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natTlsClose(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

// Ephemeral self-signed X509 cert generator (uses dlopen'd libcrypto, for offline loopback TLS/HTTPS tests)
JSVal natTlsMakeSelfSigned(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal parsePkgJsonFile(JSRuntime* rt, const std::filesystem::path& pkgJson) {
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

std::string resolveConditionalTarget(JSRuntime* rt, JSVal v, bool isImport) {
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

std::string matchPatternMap(JSRuntime* rt, JSObject* mapObj, std::string_view key, bool isImport) {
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

bool isNearestPkgEsm(JSRuntime* rt, const std::filesystem::path& filePath) {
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

JSVal natImportMetaResolve(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal makeImportMetaObj(JSRuntime* rt, const std::string& absPath, const std::string& modDir) {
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

[[gnu::noinline, gnu::cold]] std::string tryResolveFileTier1(const std::filesystem::path& base) {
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

[[gnu::noinline, gnu::cold]] std::string tryResolvePkgDirTier1(JSRuntime* rt, const std::filesystem::path& dir,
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
    probe.inHostModule = true;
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

JSVal natCreateRequireBound(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natCreateRequireResolveBound(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

JSVal natModuleCreateRequire(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

// --- Tier 1 Runtime Initialization & Lazy Module Dispatch ---

JSVal getTlsNativeBridge(JSRuntime* rt) {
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

JSVal getTier1NativeBridge(JSRuntime* rt) {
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

void ensureTier1CoreBundle(JSRuntime* rt) {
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

void attachCryptoTier1Exts(JSRuntime* rt) {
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

[[gnu::noinline, gnu::cold]] JSVal makeUdpAddrObj(JSRuntime* rt, const struct sockaddr_in& sa) {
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

[[gnu::noinline, gnu::cold]] JSVal natUdpCreate(JSRuntime* rt, JSVal, const JSVal*, u32) {
  int fd = ::socket(AF_INET, SOCK_DGRAM, 0);
  if (fd < 0)
    return makeTcpErrObj(rt, "socket", errno);
  int one = 1;
  ::setsockopt(fd, SOL_SOCKET, SO_REUSEADDR, &one, sizeof(one));
  ::fcntl(fd, F_SETFL, O_NONBLOCK);
  ::fcntl(fd, F_SETFD, FD_CLOEXEC);
  return fromNum((double)fd);
}

[[gnu::noinline, gnu::cold]] JSVal natUdpBind(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natUdpAddress(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : -1;
  struct sockaddr_in sa{};
  socklen_t slen = sizeof(sa);
  if (fd < 0 || ::getsockname(fd, (struct sockaddr*)&sa, &slen) != 0)
    return makeTcpErrObj(rt, "getsockname", fd < 0 ? EBADF : errno);
  return makeUdpAddrObj(rt, sa);
}

[[gnu::noinline, gnu::cold]] JSVal natUdpSend(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natUdpRecv(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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

[[gnu::noinline, gnu::cold]] JSVal natUdpClose(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  int fd = n > 0 ? toInt32(a[0]) : -1;
  if (fd >= 0) {
    getTier1(rt).unwatchFd(fd);
    ::close(fd);
  }
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal natSetDgramTick(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  getTier1(rt).dgramTickFn = (n > 0 && isTag(a[0], TAG_FUNC)) ? a[0] : JS_UNDEF;
  return JS_UNDEF;
}

[[gnu::noinline, gnu::cold]] JSVal natVmCompileCheck(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string src = n > 0 ? rt->toString(a[0]) : "";
  OnFrame<Parser> parser(rt, src, rt);
  parser.parseProgram();
  return JS_TRUE;
}

[[gnu::noinline, gnu::cold]] JSVal natVmRunInThisContext(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
  std::string src = n > 0 ? rt->toString(a[0]) : "";
  return rt->evalSource(src, true);
}

[[gnu::noinline, gnu::cold]] JSVal natVmRunInContext(JSRuntime* rt, JSVal, const JSVal* a, u32 n) {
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
    OnFrame<Parser> parser(rt, src, rt);
    Ast* prog = parser.parseProgram();
    OnFrame<Compiler> comp(rt, *rt);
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

// --- Round 6 Web/Node Globals Bootstrap: MessageChannel, MessagePort, WebSocket (RFC 6455) ---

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

void attachFsTier1Exts(JSRuntime* rt) {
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

JSVal natProcessStdinGetter(JSRuntime* rt, JSVal, const JSVal*, u32) {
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

  // Function.prototype.toString, Error.captureStackTrace & stackTraceLimit
  addM(fnProto, "toString", natFnToString);
  addM(errorCtor->props, "captureStackTrace", natErrorCaptureStackTrace);
  setObjProp(errorCtor->props, internProp("stackTraceLimit"), fromNum(10.0));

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

[[gnu::noinline, gnu::cold]] void writeTestFileTier1(const std::filesystem::path& p, const char* body) {
  if (FILE* f = std::fopen(p.c_str(), "wb")) {
    std::fputs(body, f);
    std::fclose(f);
  }
}

[[gnu::noinline, gnu::cold]] int runTier1SelfTests(bool dumpIr, bool verifyIr) {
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
    OnFrame<Compiler> c(&rt, rt);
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
