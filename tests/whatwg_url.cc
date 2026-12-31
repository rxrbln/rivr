// Fixed cases of the URL parser of examples/vm/vm_whatwg_url.h; tests/whatwg_url.sh builds and runs it
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <algorithm>
#include <cstdio>
#include "examples/vm/vm_whatwg_url.h"

// Address, base, attribute that is set, its value, href afterwards; nullptr: none, or no URL.
// "node differs": the URL Standard is followed where node's parser does something else.
static const struct {
  const char *url, *base, *attr, *value, *href;
} kCases[] = {
    {" \011HTTP://A.b\012/x y/\360\237\230\200\?a b'#` ", nullptr, nullptr, nullptr, "http://a.b/x%20y/%F0%9F%98%80\?a%20b%27#%60"},
    {"http://h", nullptr, nullptr, nullptr, "http://h/"},
    {"http:h", nullptr, nullptr, nullptr, "http://h/"},
    {"http:\\\\h\\a\\..\\b", nullptr, nullptr, nullptr, "http://h/b"},
    {"http://u:p:q@@h:80/", nullptr, nullptr, nullptr, "http://u:p%3Aq%40@h/"},
    {"http://@h", nullptr, nullptr, nullptr, "http://h/"},
    {"http://:@h", nullptr, nullptr, nullptr, "http://h/"},
    {"https://h:443/", nullptr, nullptr, nullptr, "https://h/"},
    {"http://h:0080/", nullptr, nullptr, nullptr, "http://h/"},
    {"http://h:0/", nullptr, nullptr, nullptr, "http://h:0/"},
    {"ws://h:80\?q", nullptr, nullptr, nullptr, "ws://h/\?q"},
    {"ftp://h:21/%7Ea", nullptr, nullptr, nullptr, "ftp://h/%7Ea"},
    {"", nullptr, nullptr, nullptr, nullptr},
    {"x", nullptr, nullptr, nullptr, nullptr},
    {"//h", nullptr, nullptr, nullptr, nullptr},
    {"http://", nullptr, nullptr, nullptr, nullptr},
    {"http://a b", nullptr, nullptr, nullptr, nullptr},
    {"http://%zz/", nullptr, nullptr, nullptr, nullptr},
    {"http://a%00b", nullptr, nullptr, nullptr, nullptr},
    {"http://a%", nullptr, nullptr, nullptr, nullptr},
    {"http://h:65536", nullptr, nullptr, nullptr, nullptr},
    {"http://h:8x", nullptr, nullptr, nullptr, nullptr},
    {"http://u@/x", nullptr, nullptr, nullptr, nullptr},
    {"http://:80", nullptr, nullptr, nullptr, nullptr},
    {"http://[::1", nullptr, nullptr, nullptr, nullptr},
    {"http://[1::2::3]", nullptr, nullptr, nullptr, nullptr},
    {"http://[1:2:3:4:5:6:7:8:9]", nullptr, nullptr, nullptr, nullptr},
    {"http://[::1.2.3]", nullptr, nullptr, nullptr, nullptr},
    {"http://[::1.2.3.256]", nullptr, nullptr, nullptr, nullptr},
    {"http://[::01.2.3.4]", nullptr, nullptr, nullptr, nullptr},
    {"http://[::1%eth0]", nullptr, nullptr, nullptr, nullptr},
    {"http://[1:2:3:4:5:6:7:]", nullptr, nullptr, nullptr, nullptr},
    {"http://1.2.3.4.5", nullptr, nullptr, nullptr, nullptr},
    {"http://256.1.1.1", nullptr, nullptr, nullptr, nullptr},
    {"http://4294967296", nullptr, nullptr, nullptr, nullptr},
    {"http://08.1", nullptr, nullptr, nullptr, nullptr},
    {"http://1..2", nullptr, nullptr, nullptr, nullptr},
    {"http://a.1", nullptr, nullptr, nullptr, nullptr},
    {"http://a.0x1g.09", nullptr, nullptr, nullptr, nullptr},
    {"foo://a b", nullptr, nullptr, nullptr, nullptr},
    {"foo://a<b", nullptr, nullptr, nullptr, nullptr},
    {"foo://h:x", nullptr, nullptr, nullptr, nullptr},
    {"1a:b", nullptr, nullptr, nullptr, nullptr},
    {":x", nullptr, nullptr, nullptr, nullptr},
    {"http://a|b", nullptr, nullptr, nullptr, nullptr},
    {"http://a^b", nullptr, nullptr, nullptr, nullptr},
    {"http://1.2.3", nullptr, nullptr, nullptr, "http://1.2.0.3/"},
    {"http://0x7f.1", nullptr, nullptr, nullptr, "http://127.0.0.1/"},
    {"http://0377.0.0.1.", nullptr, nullptr, nullptr, "http://255.0.0.1/"},
    {"http://4294967295", nullptr, nullptr, nullptr, "http://255.255.255.255/"},
    {"http://0x", nullptr, nullptr, nullptr, "http://0.0.0.0/"},
    {"http://1.2.3.4x", nullptr, nullptr, nullptr, "http://1.2.3.4x/"},
    {"http://%31%2e2.3.4", nullptr, nullptr, nullptr, "http://1.2.3.4/"},
    {"foo://1.2.3", nullptr, nullptr, nullptr, "foo://1.2.3"},
    {"http://[1:0:0:4:0:0:0:8]", nullptr, nullptr, nullptr, "http://[1:0:0:4::8]/"},
    {"http://[::ffff:1.2.3.4]", nullptr, nullptr, nullptr, "http://[::ffff:102:304]/"},
    {"http://[0:0:0:0:0:0:0:0]", nullptr, nullptr, nullptr, "http://[::]/"},
    {"http://[1:2:3:4:5:6:7::]", nullptr, nullptr, nullptr, "http://[1:2:3:4:5:6:7:0]/"},
    {"http://[ABCD::]:81", nullptr, nullptr, nullptr, "http://[abcd::]:81/"},
    {"foo://[1:0::]/", nullptr, nullptr, nullptr, "foo://[1::]/"},
    {"foo://\303\244%C3", nullptr, nullptr, nullptr, "foo://%C3%A4%C3"},
    {"foo://H/\303\244{}", nullptr, nullptr, nullptr, "foo://H/%C3%A4%7B%7D"},
    {"foo:a b", nullptr, nullptr, nullptr, "foo:a b"},
    {"foo:a b \?\303\244 '", nullptr, nullptr, nullptr, "foo:a b%20\?%C3%A4%20'"},
    {"foo:/a/../b", nullptr, nullptr, nullptr, "foo:/b"},
    {"foo:/.//b", nullptr, nullptr, nullptr, "foo:/.//b"},
    {"foo:", nullptr, nullptr, nullptr, "foo:"},
    {"foo://", nullptr, nullptr, nullptr, "foo://"},
    {"javascript:a(\"<b>\")", nullptr, nullptr, nullptr, "javascript:a(\"<b>\")"},
    {"mailto:a@b\?subject=x y", nullptr, nullptr, nullptr, "mailto:a@b\?subject=x%20y"},
    {"data:text/html,<p>\303\244", nullptr, nullptr, nullptr, "data:text/html,<p>%C3%A4"},
    {"http://h/a/./b/%2E/c/%2e%2E/d/..", nullptr, nullptr, nullptr, "http://h/a/b/"},
    {"http://h/..//x", nullptr, nullptr, nullptr, "http://h//x"},
    {"http://h/a/.../b", nullptr, nullptr, nullptr, "http://h/a/.../b"},
    {"http://h/%41%zz\\^|`", nullptr, nullptr, nullptr, "http://h/%41%zz/%5E|%60"},
    {"http://h/\?`{}|^\"<>", nullptr, nullptr, nullptr, "http://h/\?`{}|^%22%3C%3E"},
    {"http://h/\?#", nullptr, nullptr, nullptr, "http://h/\?#"},
    {"http://h/#a#b\?c", nullptr, nullptr, nullptr, "http://h/#a#b\?c"},
    {"file:///C|/a/../..", nullptr, nullptr, nullptr, "file:///C:/"},
    {"file:c:\\x", nullptr, nullptr, nullptr, "file:///c:/x"},
    {"file://localhost/x", nullptr, nullptr, nullptr, "file:///x"},
    {"file://C:/x", nullptr, nullptr, nullptr, "file:///C:/x"},
    {"file://h/C:/../y", nullptr, nullptr, nullptr, "file://h/C:/y"},
    {"file:", nullptr, nullptr, nullptr, "file:///"},
    {"file:////x", nullptr, nullptr, nullptr, "file:////x"},
    {"file://a b/", nullptr, nullptr, nullptr, nullptr},
    {"file:/C|a", nullptr, nullptr, nullptr, "file:///C|a"},
    {"", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/c\?q"},
    {"#", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/c\?q#"},
    {"\?", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/c\?"},
    {"d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/d"},
    {"../../../d\?x", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/d\?x"},
    {".", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/"},
    {"/d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/d"},
    {"//i/d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://i/d"},
    {"\\\\i\\d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://i/d"},
    {"http:d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/d"},
    {"http:/d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/d"},
    {"https:d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "https://d/"},
    {"foo:d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "foo:d"},
    {";d", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/;d"},
    {"d:", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "d:"},
    {"./d:e", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://u:p@h:81/a/b/d:e"},
    {"///i", "http://u:p@h:81/a/b/c\?q#f", nullptr, nullptr, "http://i/"},
    {"x", "foo:a", nullptr, nullptr, nullptr},
    {"#x", "foo:a\?q#y", nullptr, nullptr, "foo:a\?q#x"},
    {"", "foo:a#y", nullptr, nullptr, nullptr},
    {"../x", "foo://h/a/b", nullptr, nullptr, "foo://h/x"},
    {"//i", "foo:/a", nullptr, nullptr, "foo://i"},
    {"..//x", "foo:/a", nullptr, nullptr, "foo:/.//x"},
    {"D|/y", "file:///C:/x", nullptr, nullptr, "file:///D:/y"},
    {"/y", "file:///C:/x/z", nullptr, nullptr, "file:///C:/y"},
    {"..", "file:///C:/x", nullptr, nullptr, "file:///C:/"},
    {"//i/y", "file:///C:/x", nullptr, nullptr, "file://i/y"},
    {"\?q", "file://h/x\?r", nullptr, nullptr, "file://h/x\?q"},
    {"y", "file:", nullptr, nullptr, "file:///y"},
    {"x", "nope", nullptr, nullptr, nullptr},
    {"http://h:81/", nullptr, "protocol", "https:x", "https://h:81/"},
    {"http://h:443/", nullptr, "protocol", "https", "https://h/"},
    {"http://h/", nullptr, "protocol", "foo", "http://h/"},
    {"http://h/", nullptr, "protocol", "1", "http://h/"},
    {"http://u@h/", nullptr, "protocol", "file", "http://u@h/"},
    {"foo://h/", nullptr, "protocol", "b+r", "b+r://h/"},
    {"http://h/", nullptr, "username", "a@:\303\244", "http://a%40%3A%C3%A4@h/"},
    {"http://a:b@h/", nullptr, "username", "", "http://:b@h/"},
    {"http://a:b@h/", nullptr, "password", "", "http://a@h/"},
    {"file:///x", nullptr, "username", "a", "file:///x"},
    {"foo:x", nullptr, "password", "a", "foo:x"},
    {"http://h:81/x", nullptr, "host", "i:82/y", "http://i:82/x"},
    {"http://h:81/x", nullptr, "host", "i", "http://i:81/x"},
    {"http://h:81/x", nullptr, "host", "i:", "http://i:81/x"},
    {"http://h:81/x", nullptr, "host", "i:x", "http://i:81/x"},
    {"http://h/x", nullptr, "host", "", "http://h/x"},
    {"http://h/x", nullptr, "host", "a b", "http://h/x"},
    {"foo://h/x", nullptr, "host", "", "foo:///x"},
    {"foo:x", nullptr, "host", "i", "foo:x"},
    {"http://h:81/", nullptr, "hostname", "i:82", "http://h:81/"},
    {"http://h/", nullptr, "hostname", "0x1", "http://0.0.0.1/"},
    {"file://h/x", nullptr, "host", "", "file:///x"},
    {"file:///x", nullptr, "hostname", "localhost", "file:///x"},
    {"foo://u@h/", nullptr, "host", "", "foo://u@h/"},
    {"http://h/", nullptr, "port", "82x", "http://h:82/"},
    {"http://h:81/", nullptr, "port", "80", "http://h/"},
    {"http://h:81/", nullptr, "port", "", "http://h/"},
    {"http://h:81/", nullptr, "port", "65536", "http://h:81/"},
    {"http://h:81/", nullptr, "port", "x", "http://h:81/"},
    {"file://h/", nullptr, "port", "1", "file://h/"},
    {"http://h/x\?q#f", nullptr, "pathname", "a/../b\?#\303\244", "http://h/b%3F%23%C3%A4\?q#f"},
    {"http://h/x", nullptr, "pathname", "", "http://h/"},
    {"foo://h/x", nullptr, "pathname", "", "foo://h"},
    {"foo:x", nullptr, "pathname", "y", "foo:x"},
    {"foo:/x", nullptr, "pathname", "//y", "foo:/.//y"},
    {"http://h/\?q", nullptr, "search", "\?a'#", "http://h/\?a%27%23"},
    {"foo://h\?q", nullptr, "search", "a'", "foo://h\?a'"},
    {"http://h/\?q#f", nullptr, "search", "", "http://h/#f"},
    {"http://h/", nullptr, "search", "\?", "http://h/\?"},
    {"http://h/#f", nullptr, "hash", "#a b", "http://h/#a%20b"},
    {"http://h/#f", nullptr, "hash", "", "http://h/"},
    {"http://h/", nullptr, "hash", "#", "http://h/#"},
    {"file:a:b/c/../../x", nullptr, nullptr, nullptr, "file:///x"},  // node differs
    {"file:a:b/c", nullptr, nullptr, nullptr, "file:///a:b/c"},
    {"foo:/x", nullptr, "hostname", "", "foo:///x"},  // node differs
    {"foo:/.//x", nullptr, "host", "h", "foo://h//x"},
    {"foo://h:0/", nullptr, "protocol", "bar", "bar://h:0/"},  // node differs
};

static void set(VmUrl& u, std::string_view attr, std::string_view v) {
  if (attr == "protocol")
    u.setProtocol(v, nullptr);
  else if (attr == "username")
    u.setUsername(v);
  else if (attr == "password")
    u.setPassword(v);
  else if (attr == "host" || attr == "hostname")
    u.setHost(v, nullptr, attr == "hostname");
  else if (attr == "port")
    u.setPort(v, nullptr);
  else if (attr == "pathname")
    u.setPathname(v, nullptr);
  else if (attr == "search")
    u.setSearch(v, nullptr);
  else
    u.setHash(v, nullptr);
}

int main() {
  int bad = 0;
  auto check = [&](const std::string& what, const std::string& got, const std::string& want) {
    if (got != want) {
      printf("%s: %s, not %s\n", what.c_str(), got.c_str(), want.c_str());
      bad++;
    }
  };
  for (const auto& c : kCases) {
    VmUrl base, u;
    const bool ok = (!c.base || base.parse(c.base, nullptr, nullptr)) && u.parse(c.url, c.base ? &base : nullptr, nullptr);
    if (ok && c.attr)
      set(u, c.attr, c.value);
    const std::string got = ok ? u.href() : "no URL";
    check(std::string(c.url) + (c.base ? std::string(" with base ") + c.base : "") + (c.attr ? std::string(" ") + c.attr + " = " + c.value : ""), got,
          c.href ? c.href : "no URL");
    // What was written is read as the same
    VmUrl again;
    if (ok)
      check("again " + got, again.parse(got, nullptr, nullptr) ? again.href() : "no URL", got);
  }
  VmUrl u;
  auto origin = [&](const char* s) { return u.parse(s, nullptr, nullptr) ? u.origin() : "no URL"; };
  check("origin", origin("https://u@h:81/x"), "https://h:81");
  check("origin of blob:", origin("blob:https://h/x"), "https://h");
  check("origin of file:", origin("file:///x") + origin("foo://h") + origin("blob:foo://h"), "nullnullnull");
  // Names get to the hook percent-decoded, plain ones do not
  auto ascii = [](std::string_view name, std::string& out) {
    out = "x" + std::to_string(name.size());
    return name.back() != '!';
  };
  check("host by the hook", u.parse("http://%C3%A4.b/", nullptr, ascii) ? u.href() : "no URL", "http://x4/");
  check("host with xn--", u.parse("http://a.Xn--b/", nullptr, ascii) ? u.href() : "no URL", "http://x7/");
  check("plain host", u.parse("http://A.b/", nullptr, ascii) ? u.href() : "no URL", "http://a.b/");
  check("host that the hook refuses", u.parse("http://\303\244!/", nullptr, ascii) ? u.href() : "no URL", "no URL");
  auto latin = [](std::string_view s, std::string& out) {
    for (size_t i = 0; i < s.size(); i++)
      if ((unsigned char)s[i] == 0xc3)
        out += (char)(s[++i] + 0x40);
      else if ((unsigned char)s[i] == 0xe2)
        out += "%26%238364%3B", i += 2;
      else
        out += s[i];
  };
  auto query = [&](const char* s) { return u.parse(s, nullptr, nullptr, VmUrl::NONE, latin) ? u.href() : "no URL"; };
  check("query in Latin-1", query("http://h/\303\244?\303\244'\342\202\254#\303\244"), "http://h/%C3%A4?%E4%27%26%238364%3B#%C3%A4");
  check("query of ws: and foo:", query("ws://h/?\303\244") + query("foo:?\303\244"), "ws://h/?%C3%A4foo:?%C3%A4");
  if (!bad)
    printf("whatwg_url: %zu cases right\n", sizeof kCases / sizeof *kCases);
  return bad != 0;
}
