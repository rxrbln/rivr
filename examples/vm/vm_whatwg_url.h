// URLs as the URL Standard (https://url.spec.whatwg.org) parses, changes and writes them; texts are UTF-8
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

struct VmUrl {
  // Turns the name of a host, percent-decoded, into its ASCII form; false if it is none
  using ToAscii = bool (*)(std::string_view name, std::string& out);
  // Query in the encoding of its document: raw bytes, characters that it lacks as %26%23NNNN%3B
  using EncodeQuery = void (*)(std::string_view utf8, std::string& bytes);

  std::string scheme, username, password, host, port, opaquePath, query, fragment;
  std::vector<std::string> path;
  bool hasHost = false, isOpaque = false, hasQuery = false, hasFragment = false;

  enum State { NONE, SCHEME_START, SCHEME, NO_SCHEME, SPECIAL_RELATIVE_OR_AUTHORITY, PATH_OR_AUTHORITY, RELATIVE, RELATIVE_SLASH,
               SPECIAL_AUTHORITY_SLASHES, SPECIAL_AUTHORITY_IGNORE_SLASHES, AUTHORITY, HOST, HOSTNAME, PORT, FILE, FILE_SLASH, FILE_HOST,
               PATH_START, PATH, OPAQUE_PATH, QUERY, FRAGMENT };

  static int defaultPort(std::string_view s) {
    return s == "http" || s == "ws" ? 80 : s == "https" || s == "wss" ? 443 : s == "ftp" ? 21 : -1;
  }
  static bool specialScheme(std::string_view s) { return s == "file" || defaultPort(s) >= 0; }
  bool special() const { return specialScheme(scheme); }
  bool cannotHaveCredentials() const { return !hasHost || host.empty() || scheme == "file"; }

  std::string pathname() const {
    if (isOpaque)
      return opaquePath;
    std::string out;
    for (const std::string& s : path)
      (out += '/') += s;
    return out;
  }
  std::string hostPort() const { return port.empty() ? host : host + ":" + port; }
  std::string href(bool withFragment = true) const {
    std::string out = scheme + ":";
    if (hasHost) {
      out += "//";
      if (!username.empty() || !password.empty()) {
        out += username;
        if (!password.empty())
          (out += ':') += password;
        out += '@';
      }
      out += hostPort();
    } else if (!isOpaque && path.size() > 1 && path[0].empty()) {
      out += "/.";
    }
    out += pathname();
    if (hasQuery)
      (out += '?') += query;
    if (hasFragment && withFragment)
      (out += '#') += fragment;
    return out;
  }
  std::string origin() const {
    if (scheme == "blob" && isOpaque) {
      VmUrl in;
      if (in.parse(opaquePath, nullptr, nullptr) && (in.scheme == "http" || in.scheme == "https"))
        return in.origin();
      return "null";
    }
    return defaultPort(scheme) >= 0 ? scheme + "://" + hostPort() : "null";
  }

  // --- Percent-encoding
  enum EncodeSet { CONTROL, IN_FRAGMENT, IN_QUERY, IN_SPECIAL_QUERY, IN_PATH, IN_USERINFO };
  static bool mustEncode(unsigned char c, EncodeSet set) {
    if (c <= 0x1f || c > 0x7e)
      return true;
    auto in = [&](const char* s) { return std::string_view(s).find((char)c) != std::string_view::npos; };
    switch (set) {
    case CONTROL: return false;
    case IN_FRAGMENT: return in(" \"<>`");
    case IN_QUERY: return in(" \"#<>");
    case IN_SPECIAL_QUERY: return in(" \"#<>'");
    case IN_PATH: return in(" \"#<>?^`{}");
    case IN_USERINFO: return in(" \"#<>?^`{}/:;=@[\\]|");
    }
    return false;
  }
  static void encodeByte(std::string& out, unsigned char c, EncodeSet set) {
    static constexpr char kHex[] = "0123456789ABCDEF";
    if (mustEncode(c, set))
      ((out += '%') += kHex[c >> 4]) += kHex[c & 15];
    else
      out += (char)c;
  }
  static std::string encode(std::string_view s, EncodeSet set) {
    std::string out;
    out.reserve(s.size());
    for (char c : s)
      encodeByte(out, (unsigned char)c, set);
    return out;
  }
  static int hexVal(char c) {
    return c >= '0' && c <= '9' ? c - '0' : (c | 32) >= 'a' && (c | 32) <= 'f' ? (c | 32) - 'a' + 10 : -1;
  }
  static std::string decode(std::string_view s) {
    std::string out;
    for (size_t i = 0; i < s.size(); i++)
      if (s[i] == '%' && i + 2 < s.size() && hexVal(s[i + 1]) >= 0 && hexVal(s[i + 2]) >= 0) {
        out += (char)(hexVal(s[i + 1]) * 16 + hexVal(s[i + 2]));
        i += 2;
      } else {
        out += s[i];
      }
    return out;
  }

  // --- Hosts
  static bool isDigit(char c) { return c >= '0' && c <= '9'; }
  static bool isAlpha(char c) { return (c | 32) >= 'a' && (c | 32) <= 'z'; }
  // One part of an IPv4 address: decimal, octal or hexadecimal; saturates
  static bool ipv4Number(std::string_view s, uint64_t& out) {
    if (s.empty())
      return false;
    unsigned base = 10;
    if (s.size() >= 2 && s[0] == '0' && (s[1] | 32) == 'x') {
      s.remove_prefix(2);
      base = 16;
    } else if (s.size() >= 2 && s[0] == '0') {
      s.remove_prefix(1);
      base = 8;
    }
    out = 0;
    for (char c : s) {
      const int d = hexVal(c);
      if (d < 0 || (unsigned)d >= base)
        return false;
      if (out <= UINT32_MAX)
        out = out * base + (unsigned)d;
    }
    return true;
  }
  static bool endsInNumber(std::string_view s) {
    if (!s.empty() && s.back() == '.')
      s.remove_suffix(1);
    const size_t dot = s.rfind('.');
    const std::string_view last = dot == std::string_view::npos ? s : s.substr(dot + 1);
    uint64_t v;
    return (!last.empty() && last.find_first_not_of("0123456789") == std::string_view::npos) || ipv4Number(last, v);
  }
  static bool parseIpv4(std::string_view s, std::string& out) {
    if (!s.empty() && s.back() == '.')
      s.remove_suffix(1);
    uint64_t part[4], addr = 0;
    size_t n = 0;
    for (size_t pos = 0; pos <= s.size();) {
      const size_t dot = std::min(s.find('.', pos), s.size());
      if (n == 4 || !ipv4Number(s.substr(pos, dot - pos), part[n]))
        return false;
      n++;
      pos = dot + 1;
    }
    for (size_t i = 0; i < n; i++) {
      if (part[i] >= (i + 1 < n ? 256u : 1ull << (8 * (5 - n))))
        return false;
      addr += i + 1 < n ? part[i] << (8 * (3 - i)) : part[i];
    }
    out.clear();
    for (int i = 3; i >= 0; i--)
      (out += std::to_string(addr >> (8 * i) & 255)) += i ? "." : "";
    return true;
  }
  static bool parseIpv6(std::string_view s, std::string& out) {
    uint16_t a[8] = {};
    int piece = 0, compress = -1;
    size_t i = 0;
    const size_t n = s.size();
    auto at = [&](size_t k) { return k < n ? s[k] : '\0'; };
    if (at(0) == ':') {
      if (at(1) != ':')
        return false;
      i = 2;
      compress = ++piece;
    }
    while (i < n) {
      if (piece == 8)
        return false;
      if (s[i] == ':') {
        if (compress >= 0)
          return false;
        i++;
        compress = ++piece;
        continue;
      }
      unsigned v = 0, len = 0;
      while (len < 4 && i < n && hexVal(s[i]) >= 0) {
        v = v * 16 + (unsigned)hexVal(s[i++]);
        len++;
      }
      if (at(i) == '.') {
        if (len == 0 || piece > 6)
          return false;
        i -= len;
        int seen = 0;
        while (i < n) {
          if (seen > 0) {
            if (s[i] != '.' || seen >= 4)
              return false;
            i++;
          }
          if (!isDigit(at(i)))
            return false;
          int b = -1;
          while (i < n && isDigit(s[i])) {
            const int d = s[i] - '0';
            if (b == 0)
              return false;
            b = b < 0 ? d : b * 10 + d;
            if (b > 255)
              return false;
            i++;
          }
          a[piece] = (uint16_t)(a[piece] * 256 + b);
          seen++;
          if (seen == 2 || seen == 4)
            piece++;
        }
        if (seen != 4)
          return false;
        break;
      }
      if (at(i) == ':' && i < n) {
        if (++i == n)
          return false;
      } else if (i < n) {
        return false;
      }
      a[piece++] = (uint16_t)v;
    }
    if (compress >= 0) {
      int swaps = piece - compress;
      for (piece = 7; piece != 0 && swaps > 0; piece--, swaps--)
        std::swap(a[piece], a[compress + swaps - 1]);
    } else if (piece != 8) {
      return false;
    }
    // The longest run of zeros, two at least, becomes ::
    int best = -1, bestLen = 1;
    for (int k = 0; k < 8;) {
      int e = k;
      while (e < 8 && !a[e])
        e++;
      if (e - k > bestLen) {
        best = k;
        bestLen = e - k;
      }
      k = e + 1;
    }
    out = "[";
    for (int k = 0; k < 8; k++) {
      if (k == best) {
        out += k ? ":" : "::";
        k += bestLen - 1;
        continue;
      }
      static constexpr char kHex[] = "0123456789abcdef";
      for (int sh = 12, any = 0; sh >= 0; sh -= 4)
        if (const int d = a[k] >> sh & 15; d || any || !sh) {
          out += kHex[d];
          any = 1;
        }
      if (k < 7)
        out += ':';
    }
    out += ']';
    return true;
  }
  static bool forbiddenHostByte(unsigned char c) { return c == 0 || std::string_view("\t\n\r #/:<>?@[\\]^|").find((char)c) != std::string_view::npos; }
  static bool parseHost(std::string_view in, bool notSpecial, ToAscii toAscii, std::string& out) {
    if (!in.empty() && in[0] == '[')
      return in.back() == ']' && in.size() > 1 && parseIpv6(in.substr(1, in.size() - 2), out);
    if (notSpecial) {
      for (char c : in)
        if (forbiddenHostByte((unsigned char)c))
          return false;
      out = encode(in, CONTROL);
      return true;
    }
    const std::string name = decode(in);
    std::string ascii;
    bool plain = true;
    for (size_t i = 0; i < name.size(); i++)
      plain &= (unsigned char)name[i] < 0x80 && !((name[i] | 32) == 'x' && i + 3 < name.size() && (name[i + 1] | 32) == 'n' && name[i + 2] == '-' && name[i + 3] == '-');
    if (plain || !toAscii) {
      for (char c : name)
        ascii += c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
    } else if (!toAscii(name, ascii)) {
      return false;
    }
    if (ascii.empty())
      return false;
    for (char c : ascii)
      if (const unsigned char u = (unsigned char)c; forbiddenHostByte(u) || u <= 0x1f || u == '%' || u == 0x7f)
        return false;
    if (endsInNumber(ascii))
      return parseIpv4(ascii, out);
    out = std::move(ascii);
    return true;
  }

  // --- Paths
  static bool isDriveLetter(std::string_view s, bool normalized = false) {
    return s.size() == 2 && isAlpha(s[0]) && (s[1] == ':' || (!normalized && s[1] == '|'));
  }
  static bool startsWithDriveLetter(std::string_view s) {
    return s.size() >= 2 && isDriveLetter(s.substr(0, 2)) && (s.size() == 2 || std::string_view("/\\?#").find(s[2]) != std::string_view::npos);
  }
  // Number of dots of a segment that is . or .. in any spelling, else 0
  static int dotSegment(std::string_view s) {
    int dots = 0;
    while (!s.empty()) {
      if (s[0] == '.')
        s.remove_prefix(1);
      else if (s.size() >= 3 && s[0] == '%' && s[1] == '2' && (s[2] | 32) == 'e')
        s.remove_prefix(3);
      else
        return 0;
      if (++dots > 2)
        return 0;
    }
    return dots;
  }
  void shortenPath() {
    if (scheme == "file" && path.size() == 1 && isDriveLetter(path[0], true))
      return;
    if (!path.empty())
      path.pop_back();
  }

  // Input of scripts can have halves of characters, which count as U+FFFD
  static std::string cleaned(std::string_view in, bool trim) {
    if (trim) {
      while (!in.empty() && (unsigned char)in.front() <= ' ')
        in.remove_prefix(1);
      while (!in.empty() && (unsigned char)in.back() <= ' ')
        in.remove_suffix(1);
    }
    std::string out;
    out.reserve(in.size());
    for (size_t i = 0; i < in.size(); i++) {
      if (in[i] == '\t' || in[i] == '\n' || in[i] == '\r')
        continue;
      if ((unsigned char)in[i] == 0xed && i + 2 < in.size() && (unsigned char)in[i + 1] >= 0xa0) {
        out += "\xef\xbf\xbd";
        i += 2;
        continue;
      }
      out += in[i];
    }
    return out;
  }

  // The basic URL parser. With `override` it changes a part of this URL and may end early; false is failure
  bool parse(std::string_view input, const VmUrl* base, ToAscii toAscii, State override = NONE, EncodeQuery encodeQuery = nullptr) {
    const std::string text = cleaned(input, override == NONE);
    const std::string_view s = text;
    State state = override == NONE ? SCHEME_START : override;
    std::string buf;
    bool atSign = false, inBrackets = false, passwordSeen = false;
    if (override == NONE)
      *this = VmUrl{};
    const size_t n = s.size();
    auto rest = [&](size_t i) { return s.substr(std::min(i, n)); };
    for (size_t i = 0;; i++) {
      const bool eof = i >= n;
      const char c = eof ? '\0' : s[i];
      const bool endsPart = eof || c == '/' || c == '?' || c == '#' || (special() && c == '\\');
      switch (state) {
      case SCHEME_START:
        if (!eof && isAlpha(c)) {
          buf += (char)(c | 32);
          state = SCHEME;
        } else if (override == NONE) {
          state = NO_SCHEME;
          i--;
        } else {
          return false;
        }
        break;
      case SCHEME:
        if (!eof && (isAlpha(c) || isDigit(c) || c == '+' || c == '-' || c == '.')) {
          buf += c >= 'A' && c <= 'Z' ? (char)(c + 32) : c;
        } else if (!eof && c == ':') {
          if (override != NONE) {
            if (special() != specialScheme(buf) || (buf == "file" && (!username.empty() || !password.empty() || !port.empty())) ||
                (scheme == "file" && host.empty()))
              return true;
          }
          scheme = std::move(buf);
          buf.clear();
          if (override != NONE) {
            if (port == std::to_string(defaultPort(scheme)))
              port.clear();
            return true;
          }
          if (scheme == "file") {
            state = FILE;
          } else if (special()) {
            state = base && base->scheme == scheme ? SPECIAL_RELATIVE_OR_AUTHORITY : SPECIAL_AUTHORITY_SLASHES;
          } else if (rest(i + 1).substr(0, 1) == "/") {
            state = PATH_OR_AUTHORITY;
            i++;
          } else {
            isOpaque = true;
            state = OPAQUE_PATH;
          }
        } else if (override == NONE) {
          buf.clear();
          state = NO_SCHEME;
          i = (size_t)-1;
        } else {
          return false;
        }
        break;
      case NO_SCHEME:
        if (!base || (base->isOpaque && (eof || c != '#')))
          return false;
        if (base->isOpaque) {
          *this = *base;
          fragment.clear();
          hasFragment = true;
          state = FRAGMENT;
        } else {
          state = base->scheme == "file" ? FILE : RELATIVE;
          i--;
        }
        break;
      case SPECIAL_RELATIVE_OR_AUTHORITY:
        if (rest(i).substr(0, 2) == "//") {
          state = SPECIAL_AUTHORITY_IGNORE_SLASHES;
          i++;
        } else {
          state = RELATIVE;
          i--;
        }
        break;
      case PATH_OR_AUTHORITY:
        if (!eof && c == '/') {
          state = AUTHORITY;
        } else {
          state = PATH;
          i--;
        }
        break;
      case RELATIVE:
        scheme = base->scheme;
        if (!eof && (c == '/' || (special() && c == '\\'))) {
          state = RELATIVE_SLASH;
          break;
        }
        {
          VmUrl b = *base;
          b.hasFragment = false;
          b.fragment.clear();
          *this = std::move(b);
        }
        if (!eof && c == '?') {
          query.clear();
          hasQuery = true;
          state = QUERY;
        } else if (!eof && c == '#') {
          hasFragment = true;
          state = FRAGMENT;
        } else if (!eof) {
          query.clear();
          hasQuery = false;
          shortenPath();
          state = PATH;
          i--;
        }
        break;
      case RELATIVE_SLASH:
        if (!eof && special() && (c == '/' || c == '\\')) {
          state = SPECIAL_AUTHORITY_IGNORE_SLASHES;
        } else if (!eof && c == '/') {
          state = AUTHORITY;
        } else {
          username = base->username;
          password = base->password;
          host = base->host;
          hasHost = base->hasHost;
          port = base->port;
          state = PATH;
          i--;
        }
        break;
      case SPECIAL_AUTHORITY_SLASHES:
        state = SPECIAL_AUTHORITY_IGNORE_SLASHES;
        if (rest(i).substr(0, 2) == "//")
          i++;
        else
          i--;
        break;
      case SPECIAL_AUTHORITY_IGNORE_SLASHES:
        if (eof || (c != '/' && c != '\\')) {
          state = AUTHORITY;
          i--;
        }
        break;
      case AUTHORITY:
        if (!eof && c == '@') {
          if (atSign)
            buf.insert(0, "%40");
          atSign = true;
          for (char b : buf) {
            if (b == ':' && !passwordSeen)
              passwordSeen = true;
            else
              encodeByte(passwordSeen ? password : username, (unsigned char)b, IN_USERINFO);
          }
          buf.clear();
        } else if (endsPart) {
          if (atSign && buf.empty())
            return false;
          i -= buf.size() + 1;
          buf.clear();
          state = HOST;
        } else {
          buf += c;
        }
        break;
      case HOST:
      case HOSTNAME:
        if (override != NONE && scheme == "file") {
          i--;
          state = FILE_HOST;
        } else if (!eof && c == ':' && !inBrackets) {
          if (buf.empty() || override == HOSTNAME)
            return false;
          if (!parseHost(buf, !special(), toAscii, host))
            return false;
          hasHost = true;
          buf.clear();
          state = PORT;
        } else if (endsPart) {
          i--;
          if (special() && buf.empty())
            return false;
          if (override != NONE && buf.empty() && (!username.empty() || !password.empty() || !port.empty()))
            return false;
          std::string h;
          if (!parseHost(buf, !special(), toAscii, h))
            return false;
          host = std::move(h);
          hasHost = true;
          buf.clear();
          state = PATH_START;
          if (override != NONE)
            return true;
        } else {
          if (c == '[')
            inBrackets = true;
          else if (c == ']')
            inBrackets = false;
          buf += c;
        }
        break;
      case PORT:
        if (!eof && isDigit(c)) {
          buf += c;
        } else if (endsPart || override != NONE) {
          if (!buf.empty()) {
            unsigned v = 0;
            for (char d : buf)
              if ((v = v * 10 + (unsigned)(d - '0')) > 65535)
                return false;
            port = (int)v == defaultPort(scheme) ? std::string() : std::to_string(v);
            buf.clear();
            if (override != NONE)
              return true;
          }
          if (override != NONE)
            return false;
          state = PATH_START;
          i--;
        } else {
          return false;
        }
        break;
      case FILE:
        scheme = "file";
        host.clear();
        hasHost = true;
        if (!eof && (c == '/' || c == '\\')) {
          state = FILE_SLASH;
        } else if (base && base->scheme == "file") {
          host = base->host;
          path = base->path;
          query = base->query;
          hasQuery = base->hasQuery;
          if (!eof && c == '?') {
            query.clear();
            hasQuery = true;
            state = QUERY;
          } else if (!eof && c == '#') {
            hasFragment = true;
            state = FRAGMENT;
          } else if (!eof) {
            query.clear();
            hasQuery = false;
            if (!startsWithDriveLetter(rest(i)))
              shortenPath();
            else
              path.clear();
            state = PATH;
            i--;
          }
        } else {
          state = PATH;
          i--;
        }
        break;
      case FILE_SLASH:
        if (!eof && (c == '/' || c == '\\')) {
          state = FILE_HOST;
        } else {
          if (base && base->scheme == "file") {
            host = base->host;
            if (!startsWithDriveLetter(rest(i)) && !base->path.empty() && isDriveLetter(base->path[0], true))
              path.push_back(base->path[0]);
          }
          state = PATH;
          i--;
        }
        break;
      case FILE_HOST:
        if (eof || c == '/' || c == '\\' || c == '?' || c == '#') {
          i--;
          if (override == NONE && isDriveLetter(buf)) {
            state = PATH;  // the buffer goes on as the first segment
          } else if (buf.empty()) {
            host.clear();
            hasHost = true;
            if (override != NONE)
              return true;
            state = PATH_START;
          } else {
            std::string h;
            if (!parseHost(buf, false, toAscii, h))
              return false;
            host = h == "localhost" ? std::string() : std::move(h);
            hasHost = true;
            if (override != NONE)
              return true;
            buf.clear();
            state = PATH_START;
          }
        } else {
          buf += c;
        }
        break;
      case PATH_START:
        if (special()) {
          state = PATH;
          if (eof || (c != '/' && c != '\\'))
            i--;
        } else if (override == NONE && !eof && c == '?') {
          hasQuery = true;
          state = QUERY;
        } else if (override == NONE && !eof && c == '#') {
          hasFragment = true;
          state = FRAGMENT;
        } else if (!eof) {
          state = PATH;
          if (c != '/')
            i--;
        } else if (override != NONE && !hasHost) {
          path.push_back("");
        }
        break;
      case PATH: {
        const bool slash = !eof && (c == '/' || (special() && c == '\\'));
        if (eof || slash || (override == NONE && (c == '?' || c == '#'))) {
          const int dots = dotSegment(buf);
          if (dots == 2) {
            shortenPath();
            if (!slash)
              path.push_back("");
          } else if (dots == 1) {
            if (!slash)
              path.push_back("");
          } else {
            if (scheme == "file" && path.empty() && isDriveLetter(buf))
              buf[1] = ':';
            path.push_back(std::move(buf));
          }
          buf.clear();
          if (!eof && c == '?') {
            hasQuery = true;
            query.clear();
            state = QUERY;
          } else if (!eof && c == '#') {
            hasFragment = true;
            fragment.clear();
            state = FRAGMENT;
          }
        } else {
          encodeByte(buf, (unsigned char)c, IN_PATH);
        }
        break;
      }
      case OPAQUE_PATH:
        if (!eof && (c == '?' || c == '#')) {
          (c == '?' ? hasQuery : hasFragment) = true;
          state = c == '?' ? QUERY : FRAGMENT;
        } else if (!eof) {
          if (c == ' ' && i + 1 < n && (s[i + 1] == '?' || s[i + 1] == '#'))
            opaquePath += "%20";
          else
            encodeByte(opaquePath, (unsigned char)c, CONTROL);
        }
        break;
      case QUERY:
        if (eof || (override == NONE && c == '#')) {
          std::string bytes;
          if (encodeQuery && special() && scheme != "ws" && scheme != "wss")
            encodeQuery(buf, bytes);
          else
            bytes = std::move(buf);
          query = encode(bytes, special() ? IN_SPECIAL_QUERY : IN_QUERY);
          buf.clear();
          if (!eof) {
            hasFragment = true;
            fragment.clear();
            state = FRAGMENT;
          }
        } else {
          buf += c;
        }
        break;
      case FRAGMENT:
        if (!eof)
          encodeByte(fragment, (unsigned char)c, IN_FRAGMENT);
        break;
      case NONE: return false;
      }
      if (eof && (i >= n && i != (size_t)-1))
        break;
    }
    return true;
  }

  // --- The attributes of the class URL
  void setProtocol(std::string_view v, ToAscii f) { change(std::string(v) + ":", f, SCHEME_START); }
  void setUsername(std::string_view v) {
    if (!cannotHaveCredentials())
      username = encode(wellFormed(v), IN_USERINFO);
  }
  void setPassword(std::string_view v) {
    if (!cannotHaveCredentials())
      password = encode(wellFormed(v), IN_USERINFO);
  }
  void setHost(std::string_view v, ToAscii f, bool nameOnly) {
    if (!isOpaque)
      change(v, f, nameOnly ? HOSTNAME : HOST);
  }
  void setPort(std::string_view v, ToAscii f) {
    if (cannotHaveCredentials())
      return;
    if (v.empty())
      port.clear();
    else
      change(v, f, PORT);
  }
  void setPathname(std::string_view v, ToAscii f) {
    if (isOpaque)
      return;
    path.clear();
    parse(v, nullptr, f, PATH_START);
  }
  void setSearch(std::string_view v, ToAscii f) {
    query.clear();
    hasQuery = !v.empty();
    if (!v.empty())
      parse(v[0] == '?' ? v.substr(1) : v, nullptr, f, QUERY);
  }
  void setHash(std::string_view v, ToAscii f) {
    fragment.clear();
    hasFragment = !v.empty();
    if (!v.empty())
      parse(v[0] == '#' ? v.substr(1) : v, nullptr, f, FRAGMENT);
  }

private:
  static std::string wellFormed(std::string_view v) {
    std::string out;
    for (size_t i = 0; i < v.size(); i++)
      if ((unsigned char)v[i] == 0xed && i + 2 < v.size() && (unsigned char)v[i + 1] >= 0xa0) {
        out += "\xef\xbf\xbd";
        i += 2;
      } else {
        out += v[i];
      }
    return out;
  }
  // A part that is wrong leaves the URL as it was, but a host stays if only the port after it is wrong
  void change(std::string_view v, ToAscii f, State part) {
    VmUrl next = *this;
    if (next.parse(v, nullptr, f, part) || (part == HOST && next.hasHost && next.host != host && next.path == path))
      *this = std::move(next);
  }
};
