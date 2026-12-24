// cases that a late forwarded load decides are gone, without a warning for
// what they would read past the string (as in <regex>'s lookup_classname)
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// flags: -c
// not-on: ppc-macos
struct Ct {
  virtual char lower(char) const;
  char narrow(char, char) const;
};
struct Loc {
  const Ct* f[4];
};
unsigned long id();
[[noreturn]] void bad();
struct Mask {
  unsigned short a;
  unsigned char b;
};
struct Tr {
  Loc* loc;
  template <class F>
  Mask look(F first, F last, bool icase) const {
    const Ct* q = loc->f[id()];
    if (!q)
      bad();
    const Ct& ct(*q);
    auto read = [&]() -> char {
      if (first == last)
        return '\0';
      char c = ct.narrow(ct.lower(*first), 0);
      ++first;
      return c;
    };
    auto match = [&](const char* s) -> bool {
      do
        if (read() != *s)
          return false;
      while (*++s);
      return first == last;
    };
    switch (read()) {
    case 'a':
      if (read() == 'l')
        switch (read()) {
        case 'n':
          if (match("um"))
            return {1, 0};
          break;
        case 'p':
          if (match("ha"))
            return {2, 0};
          break;
        }
      break;
    case 'b':
      if (match("lank"))
        return {4, 0};
      break;
    case 'c':
      if (match("ntrl"))
        return {8, 0};
      break;
    case 'd':
      if (first == last || match("igit"))
        return {16, 0};
      break;
    case 'p':
      switch (read()) {
      case 'r':
        if (match("int"))
          return {32, 0};
        break;
      case 'u':
        if (match("nct"))
          return {64, 0};
        break;
      }
      break;
    case 'w':
      if (first == last)
        return {1, 1};
      break;
    }
    return {};
  }
};
bool word(const Tr* t, char c) {
  static const char s[2] = {'w'};
  Mask m = t->look(s, s + 1, false);
  return m.a & c || m.b;
}
