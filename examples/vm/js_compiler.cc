// rivr - parser of JavaScript and compiler to bytecode
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include "examples/vm/jsjit.h"

// --- Lexer ---

// The characters of an identifier from here on go to `buf`, which has `skip` bytes that do not belong to it
int Lexer::readIdent(size_t skip, int kw) {
  bool esc = false;
  while (pos < src.size()) {
    const u8 *p = (const u8*)src.data() + pos, *end = (const u8*)src.data() + src.size();
    const bool first = buf.size() == skip;
    if (*p == '\\') {
      std::string ch;
      pos++;
      if (peek() != 'u' || !readEscape(ch))
        return T_BAD;
      size_t next = 0;
      if (ch.empty() || !idChar(vmTakeChar(ch, next), first) || next != ch.size())
        return T_BAD;
      buf += ch;
      esc = true;
      continue;
    }
    const u8* q = p;
    if (!idChar(reTakeChar(q, end), first))
      break;
    buf.append((const char*)p, (const char*)q);
    pos += (size_t)(q - p);
  }
  if (buf.size() == skip)
    return T_BAD;
  if (kw != T_ID)
    return kw;
  const int k = matchKeyword(buf.data(), buf.size());
  return !esc ? k : k == T_ID || k == T_LET || k == T_OF || k == T_UNDEF ? T_ID
                                                                         : T_ESC_KW;
}

// What follows a backslash; false if that is no escape
bool Lexer::readEscape(std::string& out, std::string* rawOut) {
  if (pos >= src.size())
    return false;
  const size_t start = pos;
  bool ok = true;
  const char e = src[pos++];
  if (isLineTermAt(start)) {
    if (e == '\r' && peek() == '\n')
      pos++;
    else if ((u8)e > 127)
      pos += 2;
    if ((u8)e < 128)
      nextLine();
    if (rawOut) {
      *rawOut += '\\';
      (u8) e > 127 ? rawOut->append(src.data() + start, 3) : rawOut->append(1, '\n');
    }
    return true;
  }
  u32 v = 0;
  switch (e) {
  case 'n': out += '\n'; break;
  case 't': out += '\t'; break;
  case 'r': out += '\r'; break;
  case 'b': out += '\b'; break;
  case 'f': out += '\f'; break;
  case 'v': out += '\v'; break;
  case 'x':
    if ((ok = hexDigits(pos, 2, v))) {
      appendUtf8(out, v);
      pos += 2;
    }
    break;
  case 'u':
    if (peek() == '{') {
      size_t p = pos + 1;
      for (int h; p < src.size() && v <= 0x10ffff && (h = hexVal(src[p])) >= 0; p++)
        v = v << 4 | (u32)h;
      if ((ok = p > pos + 1 && p < src.size() && src[p] == '}' && v <= 0x10ffff)) {
        appendUtf8(out, v);
        pos = p + 1;
      }
    } else if ((ok = hexDigits(pos, 4, v))) {
      pos += 4;
      u32 lo;
      if (v >= 0xd800 && v <= 0xdbff && peek() == '\\' && peek(1) == 'u' && hexDigits(pos + 2, 4, lo) && lo >= 0xdc00 && lo <= 0xdfff) {
        pos += 6;
        v = 0x10000 + (((v - 0xd800) << 10) | (lo - 0xdc00));
      }
      appendUtf8(out, v);
    }
    break;
  default:
    if (e < '0' || e > '9') {
      out += e;
      break;
    }
    legacy |= e != '0' || (peek() >= '0' && peek() <= '9');
    if (e > '7') {
      out += e;
      break;
    }
    v = (u32)(e - '0');
    for (int left = e < '4' ? 2 : 1; left && peek() >= '0' && peek() <= '7'; left--)
      v = v * 8 + (u32)(src[pos++] - '0');
    appendUtf8(out, v);
  }
  if (rawOut) {
    *rawOut += '\\';
    rawOut->append(src.data() + start, pos - start);
  }
  return ok;
}

// Digits with single underscores between them go to `to`
bool Lexer::digits(int base, std::string& to) {
  const size_t from = pos;
  for (; pos < src.size(); pos++) {
    const int v = src[pos] == '_' ? 0 : hexVal(src[pos]);
    if (v < 0 || v >= base)
      break;
    if (src[pos] != '_')
      to += src[pos];
    else if (pos == from || src[pos - 1] == '_')
      return false;
  }
  return pos == from || src[pos - 1] != '_';
}

int Lexer::scanNumber() {
  const char c = src[pos], x = c == '0' ? (char)(peek(1) | 32) : '\0';
  if (const int base = x == 'x' ? 16 : x == 'o' ? 8
                                   : x == 'b'   ? 2
                                                : 0) {
    const size_t s = pos;
    buf.assign({'0', x});
    pos += 2;
    if (!digits(base, buf) || buf.size() == 2)
      return T_BAD;
    if (peek() == 'n') {
      pos++;
      text = keep(buf, s);
      return numberEnd(T_BIGINT);
    }
    num = strToNum(buf);
    return numberEnd(T_NUM);
  }
  // Up to 15 digits are exact in a double
  const size_t s = pos;
  u64 iv = 0;
  bool octal = true;
  for (; (unsigned)(peek() - '0') <= 9u; pos++) {
    iv = iv * 10u + (u64)(src[pos] - '0');
    octal &= src[pos] < '8';
  }
  legacy = c == '0' && pos - s > 1;
  if (legacy && octal) {
    num = strToNum("0o" + std::string(src.substr(s, pos - s)));
    return numberEnd(T_NUM);
  }
  if (pos > s && pos - s <= 15u && (pos >= src.size() || (peek() != '.' && (u8)peek() < 128 && !id1Ascii((u8)peek()) && peek() != '\\'))) {
    num = (double)iv;
    return T_NUM;
  }
  pos = s;
  std::string& clean = buf;
  clean.clear();
  if (!digits(10, clean) || (c == '0' && src.substr(s + 1, 1) == "_") || (legacy && pos - s != clean.size()))
    return T_BAD;
  if (peek() == 'n' && !legacy) {
    pos++;
    text = keep(clean, s);
    return numberEnd(T_BIGINT);
  }
  if (peek() == '.') {
    clean += src[pos++];
    if (!digits(10, clean))
      return T_BAD;
  }
  if ((peek() | 32) == 'e') {
    clean += src[pos++];
    if (peek() == '+' || peek() == '-')
      clean += src[pos++];
    const size_t n = clean.size();
    if (!digits(10, clean) || clean.size() == n)
      return T_BAD;
  }
  num = strtod(clean.c_str(), nullptr);
  return numberEnd(T_NUM);
}

// A part of a template from here on
int Lexer::scanTemplate(int atEnd, int atHole) {
  const size_t from = pos;
  buf.clear();
  rawBuf.clear();
  int k = T_BAD;
  while (pos < src.size() && k == T_BAD) {
    const char c = src[pos++];
    if (c == '`') {
      k = atEnd;
    } else if (c == '$' && peek() == '{') {
      pos++;
      k = atHole;
    } else if (c == '\\') {
      templateEscape();
    } else {
      if (c == '\r' && peek() == '\n')
        pos++;
      buf.push_back(c == '\r' ? '\n' : c);
      rawBuf.push_back(c == '\r' ? '\n' : c);
      if (c == '\r' || c == '\n')
        nextLine();
    }
  }
  text = keep(buf, from);
  rawText = keep(rawBuf, from);
  return k;
}

int Lexer::next() {
  prevEnd = pos;
  prevLine = line;
  prevLineStart = lineStart;
  hadNewline = false;
  const bool first = !pos;
  const char* data = src.data();
  const size_t sz = src.size();
  while (pos < sz) {
    unsigned char uc = (unsigned char)data[pos];
    if (uc == ' ' || uc == '\t' || uc == '\v' || uc == '\f') {
      pos++;
    } else if (uc == '\n') {
      hadNewline = true;
      pos++;
      line++;
      lineStart = pos;
    } else if (uc == '\r') {
      hadNewline = true;
      pos++;
      if (pos < sz && data[pos] == '\n')
        pos++;
      line++;
      lineStart = pos;
    } else if (uc == '/' && pos + 1 < sz && (data[pos + 1] == '/' || data[pos + 1] == '*')) {
      if (data[pos + 1] == '/') {
        pos += 2;
        while (pos < sz) {
          unsigned char cc = (unsigned char)data[pos];
          if (cc == '\n' || cc == '\r' || (cc == 0xe2 && isLineTermAt(pos)))
            break;
          pos++;
        }
      } else {
        for (pos += 2; pos + 1 < sz && !(data[pos] == '*' && data[pos + 1] == '/');) {
          unsigned char cc = (unsigned char)data[pos];
          if (cc == '\n') {
            hadNewline = true;
            pos++;
            line++;
            lineStart = pos;
          } else if (cc == '\r') {
            hadNewline = true;
            pos++;
            if (pos < sz && data[pos] == '\n')
              pos++;
            line++;
            lineStart = pos;
          } else if (cc == 0xe2 && pos + 2 < sz && (unsigned char)data[pos + 1] == 0x80 &&
                     ((unsigned char)data[pos + 2] == 0xa8 || (unsigned char)data[pos + 2] == 0xa9)) {
            hadNewline = true;
            pos += 3;
            line++;
            lineStart = pos;
          } else {
            pos++;
          }
        }
        if (pos + 1 >= sz) {
          tokStart = pos = sz;
          tokLine = line;
          tokCol = (u32)(pos - lineStart) + 1;
          return kind = T_BAD;
        }
        pos += 2;
      }
    } else if (uc < 0x80) {
      if ((uc == '<' && !module && pos + 3 < sz && data[pos + 1] == '!' && data[pos + 2] == '-' && data[pos + 3] == '-') ||
          ((hadNewline || first) && uc == '-' && !module && pos + 2 < sz && data[pos + 1] == '-' && data[pos + 2] == '>'))
        while (pos < sz && !isLineTermAt(pos))
          pos++;
      else
        break;
    } else if (isLineTermAt(pos)) {
      hadNewline = true;
      pos += 3;
      line++;
      lineStart = pos;
    } else if (const size_t n = wsHead(src.substr(pos))) {
      pos += n;
    } else {
      break;
    }
  }
  tokStart = pos;
  tokLine = line;
  tokCol = (u32)(pos - lineStart + 1);
  text = {}, rawText = {}, flagsStr = {};  // a chain would load each from the one just stored in halves, and wait
  legacy = badEscape = false;
  auto finish = [&](int k) {
    // Property names after `.` or `?.` (including keywords like `obj.default / 60`)
    // are IdentifierName expressions, so a following `/` is division, never a RegExp.
    const bool afterDot = (kind == '.' || kind == T_QDOT);
    kind = k;
    allowRegex = afterDot ? false : canStartRegexAfter(k);
    return k;
  };
  if (pos >= sz)
    return finish(T_EOF);
  char c = data[pos];
  if (id0Ascii((unsigned char)c)) {
    size_t s = pos++;
    while (pos < sz && id1Ascii((unsigned char)data[pos]))
      pos++;
    if (pos >= sz || (data[pos] != '\\' && (unsigned char)data[pos] < 0x80)) {
      text = src.substr(s, pos - s);
      return finish(matchKeyword(data + s, pos - s));
    }
    buf.assign(data + s, pos - s);
    const int k = readIdent(0, T_ID);
    text = keep(buf, s);
    return finish(k);
  }
  if (c == '/' && allowRegex && peek(1) != '/' && peek(1) != '*') {
    pos++;
    bool inCls = false;
    bool closed = false;
    while (pos < sz && !isLineTermAt(pos)) {
      char ch = data[pos++];
      if (ch == '\\' && pos < sz && !isLineTermAt(pos)) {
        pos++;
        continue;
      }
      if (ch == '[')
        inCls = true;
      else if (ch == ']')
        inCls = false;
      else if (ch == '/' && !inCls) {
        closed = true;
        break;
      }
    }
    if (!closed)
      return finish(T_BAD);
    text = src.substr(tokStart + 1, pos - tokStart - 2);
    const size_t flags = pos;
    while (pos < sz && ((data[pos] >= 'a' && data[pos] <= 'z') || (data[pos] >= 'A' && data[pos] <= 'Z')))
      pos++;
    flagsStr = src.substr(flags, pos - flags);
    return finish(T_REGEX);
  }
  if (c == '#' && (id0Ascii((u8)peek(1)) || peek(1) == '\\' || (u8)peek(1) > 127)) {
    pos++;
    buf = '#';
    const int k = readIdent(1, T_PRIV_ID);
    text = keep(buf, tokStart);
    return finish(k);
  }
  if (c == '\\' || (u8)c > 127) {
    buf.clear();
    const int k = readIdent(0, T_ID);
    text = keep(buf, tokStart);
    pos = std::max(pos, tokStart + 1);
    return finish(k);
  }
  if ((c >= '0' && c <= '9') || (c == '.' && peek(1) >= '0' && peek(1) <= '9')) {
    const int k = scanNumber();
    return finish(k);
  }
  if (c == '"' || c == '\'') {
    char q = data[pos++];
    size_t seg = pos;
    bool bad = false, escaped = false;
    while (pos < sz && data[pos] != q) {
      if (data[pos] == '\n' || data[pos] == '\r')
        return finish(T_BAD);
      if (data[pos] == '\\') {
        if (!escaped)
          buf.clear();
        escaped = true;
        buf.append(data + seg, pos - seg);
        pos++;
        bad |= !readEscape(buf);
        seg = pos;
      } else {
        pos++;
      }
    }
    if (escaped)
      buf.append(data + seg, pos - seg);
    text = escaped ? std::string_view(cooked.emplace_back(buf)) : src.substr(seg, pos - seg);
    if (pos >= sz)
      return finish(T_BAD);
    pos++;
    return finish(bad ? T_BAD : T_STR);
  }
  if (c == '`') {
    pos++;
    return finish(scanTemplate(T_TPL_FULL, T_TPL_HEAD));
  }
  if (c == '.' && peek(1) == '.' && peek(2) == '.') {
    pos += 3;
    return finish(T_DOT3);
  }
  pos++;
  auto eat = [&](char ch) { return peek() == ch ? (pos++, true) : false; };
  if (c == '+')
    return finish(eat('+') ? T_INC : eat('=') ? T_PLUSEQ
                                              : '+');
  if (c == '-')
    return finish(eat('-') ? T_DEC : eat('=') ? T_MINUSEQ
                                              : '-');
  if (c == '*')
    return finish(eat('*') ? (eat('=') ? T_POWEQ : T_POW) : eat('=') ? T_STAREQ
                                                                     : '*');
  if (c == '/')
    return finish(eat('=') ? T_SLASHEQ : '/');
  if (c == '%')
    return finish(eat('=') ? T_MODEQ : '%');
  if (c == '^')
    return finish(eat('=') ? T_XOREQ : '^');
  if (c == '&')
    return finish(eat('&') ? (eat('=') ? T_ANDANDEQ : T_ANDAND) : eat('=') ? T_ANDEQ
                                                                           : '&');
  if (c == '|')
    return finish(eat('|') ? (eat('=') ? T_OROREQ : T_OROR) : eat('=') ? T_OREQ
                                                                       : '|');
  if (c == '?') {
    if (peek() == '.' && !(peek(1) >= '0' && peek(1) <= '9')) {
      pos++;
      return finish(T_QDOT);
    }
    return finish(eat('?') ? (eat('=') ? T_NULLISHEQ : T_NULLISH) : '?');
  }
  if (c == '=')
    return finish(eat('=') ? (eat('=') ? T_SEQ : T_EQ) : eat('>') ? T_ARROW
                                                                  : '=');
  if (c == '!')
    return finish(eat('=') ? (eat('=') ? T_SNE : T_NE) : '!');
  if (c == '<')
    return finish(eat('<') ? (eat('=') ? T_SHLEQ : T_SHL) : eat('=') ? T_LE
                                                                     : '<');
  if (c == '>')
    return finish(eat('>') ? (eat('>') ? (eat('=') ? T_USHREQ : T_USHR) : (eat('=') ? T_SHREQ : T_SHR)) : eat('=') ? T_GE
                                                                                                                   : '>');
  return finish((u8)c < 128 ? c : T_BAD);
}

// --- AST & Recursive-Descent Parser ---

void NameUses::add(const AstName& s, u32 fn) {
  if (names.size() * 2 >= table.size()) {
    table.assign(std::max<size_t>(table.size() * 2, 64), 0);
    for (size_t i = 0; i < names.size(); i++)
      table[slotOf(names[i]->text, names[i]->hash, names[i])] = (u32)i + 1;
  }
  u32& t = table[slotOf(s.text, s.hash, &s)];
  if (!t) {
    names.push_back(&s);
    last.push_back(~0u);
    t = (u32)names.size();
  }
  if (std::exchange(last[t - 1], fn) != fn)
    all.emplace_back(t - 1, fn);
}

void NameUses::finish() {
  start.assign(names.size() + 1, 0);
  for (const auto& [name, fn] : all)
    start[name + 1]++;
  for (size_t i = 0; i < names.size(); i++)
    start[i + 1] += start[i];
  fns.resize(all.size());
  std::vector<u32> at(start.begin(), start.end() - 1);
  for (const auto& [name, fn] : all)
    fns[at[name]++] = fn;
  for (size_t i = 0; i < names.size(); i++)
    if (!std::is_sorted(fns.begin() + start[i], fns.begin() + start[i + 1]))
      std::sort(fns.begin() + start[i], fns.begin() + start[i + 1]);
  std::vector<std::pair<u32, u32>>().swap(all);
  std::vector<u32>().swap(last);
}

// Shows what is called in an error message, in the form of V8
void appendCalleeText(const Ast* e, std::string& out, int depth) {
  static constexpr const char* kOther = "(intermediate value)";
  if (!e || depth > 16) {
    out += kOther;
    return;
  }
  auto sub = [&](const Ast* a) { appendCalleeText(a, out, depth + 1); };
  switch (e->kind) {
  case AstKind::Ident: out += e->str; return;
  case AstKind::This: out += "this"; return;
  case AstKind::Null: out += "null"; return;
  case AstKind::Undef: out += "undefined"; return;
  case AstKind::Bool: out += e->flag ? "true" : "false"; return;
  case AstKind::Num: out += JSRuntime::jsNumToStr(e->num); return;
  case AstKind::Str:
    out += '"';
    if (size_t n = 80; e->str.size() > n) {
      while (((unsigned char)e->str[n] & 0xc0) == 0x80)
        n--;
      out.append(e->str, 0, n) += "...";
    } else {
      out += e->str;
    }
    out += '"';
    return;
  case AstKind::Member:
    sub(e->a);
    (out += e->flag ? "?." : ".") += e->str;
    return;
  case AstKind::Index:
    sub(e->a);
    if (e->b && e->b->kind == AstKind::Str) {
      (out += e->flag ? "?." : ".") += e->b->str;
      return;
    }
    out += e->flag ? "?.[" : "[";
    sub(e->b);
    out += ']';
    return;
  case AstKind::Call:
    sub(e->a);
    out += "(...)";
    return;
  case AstKind::Seq:
    out += '(';
    for (size_t i = 0; i < e->list.size() && i < 16; i++) {
      if (i)
        out += " , ";
      sub(e->list[i]);
    }
    out += ')';
    return;
  case AstKind::Binary:
  case AstKind::Logical: {
    const char one[2] = {(char)e->op, 0};
    const char* op = e->op == T_OROR ? "||" : e->op == T_ANDAND        ? "&&"
                                          : e->op == T_NULLISH         ? "??"
                                          : e->op > ' ' && e->op < 127 ? one
                                                                       : nullptr;
    if (!op)
      break;
    out += '(';
    sub(e->a);
    ((out += ' ') += op) += ' ';
    sub(e->b);
    out += ')';
    return;
  }
  default: break;
  }
  out += kOther;
}

[[noreturn]] void Parser::err(const char* msg) {
  size_t len = lex.pos > lex.tokStart ? std::min<size_t>(lex.pos - lex.tokStart, 80) : 0;
  while (len && lex.tokStart + len < lex.src.size() && ((u8)lex.src[lex.tokStart + len] & 0xc0) == 0x80)
    len--;
  const std::string_view tok = lex.src.substr(std::min(lex.tokStart, lex.src.size()), len);
  const std::string_view m = msg;
  std::string text;
  if (lex.kind == T_BAD)
    text = "Invalid or unexpected token";
  else if (lex.kind == T_EOF && (m == "unexpected token" || m == "unexpected expression"))
    text = "Unexpected end of input";
  else if (m == "unexpected token" || m == "unexpected expression")
    text = lex.kind == T_STR ? "Unexpected string" : lex.kind == T_NUM || lex.kind == T_BIGINT ? "Unexpected number"
                                                                                               : (lex.kind == T_ID ? "Unexpected identifier '" : "Unexpected token '") + std::string(tok) + "'";
  else
    text = std::string(m) + (tok.empty() ? std::string() : " near '" + std::string(tok) + "'");
  fail(std::move(text));
}

JSVal Parser::errorHere(const std::string& text) {
  JSVal e = rt->newErrorObj("SyntaxError", text);
  GcFrame gf{rt->gcTop, &e, 1};
  rt->gcTop = &gf;
  std::string stack = rt->toString(rt->getProp(e, rt->propStack));
  const std::string url = rt->currentParseFile.empty() ? "<anonymous>" : rt->currentParseFile;
  stack.insert(std::min(stack.size(), text.size() + 13), "\n    at " + url + ":" + std::to_string(lex.tokLine) + ":" + std::to_string(lex.tokCol));
  rt->setHiddenProp(asPtr<JSObject>(e), rt->propStack, fromPtr(TAG_STR, rt->newString(stack)));
  rt->gcTop = gf.prev;
  rt->thrownVal = rt->placedVal = e;
  rt->throwPlace = {nullptr, ~0u, url, lex.tokLine, lex.tokCol};
  return e;
}

// ECMA-262 AssignmentTargetType; a call is an error at run time, as the web needs it
void Parser::checkTarget(const Ast* e, bool call, const char* msg) {
  switch (e->kind) {
  case AstKind::Undef: return;
  case AstKind::Ident:
    if (e->str == "__import_meta")
      break;
    if (strict && isEvalOrArgs(e->str))
      fail("Unexpected eval or arguments in strict mode");
    return;
  case AstKind::Call: call = call && !hasOptInChain(e); [[fallthrough]];
  case AstKind::Member:
  case AstKind::Index:
    if ((e->kind == AstKind::Call ? call : !hasOptInChain(e)))
      return;
    break;
  default: break;
  }
  fail(msg);
}

// A literal as the target of an assignment; patterns with a value of their own have been checked before
void Parser::checkPattern(const Ast* lit) {
  DepthScope ds(this);
  static constexpr const char* kMsg = "Invalid destructuring assignment target";
  auto element = [&](const Ast* e) {
    if ((e->kind == AstKind::Assign && e->op == '=' && !e->paren) || e->kind == AstKind::AssignPat)
      e = e->a;
    else if (isPatternLit(e))
      checkPattern(e);
    if (!isPatternLit(e))
      checkTarget(e, false, kMsg);
  };
  for (size_t i = 0; i < lit->list.size(); i++) {
    const Ast* e = lit->list[i];
    if (!e)
      continue;
    if (e->kind != AstKind::Spread) {
      element(e);
      continue;
    }
    if (i + 1 < lit->list.size() || lit->flag)
      fail("Rest element must be last element");
    if (e->a->kind == AstKind::Assign && !e->a->paren)
      fail(kMsg);
    element(e->a);
  }
  const auto& props = lit->props();
  for (size_t i = 0; i < props.size(); i++) {
    const ObjProp& p = props[i];
    if (p.accKind || p.isMethod)
      fail(kMsg);
    if (!p.isSpread) {
      element(p.val);
      continue;
    }
    if (i + 1 < props.size() || lit->flag)
      fail("Rest element must be last element");
    checkTarget(p.val, false, "`...` must be followed by an assignable reference in assignment contexts");
  }
}

// Statements up to `end`; directives at their start can make the code strict
void Parser::parseBody(Ast* blk, int end) {
  bool directives = true, octal = false;
  const bool top = std::exchange(hostModule, false) || end == T_EOF;
  while (lex.kind != end && lex.kind != T_EOF) {
    const bool str = directives && lex.kind == T_STR;
    const std::string_view raw = str ? lex.src.substr(lex.tokStart + 1, lex.pos - lex.tokStart - 2) : std::string_view();
    octal |= str && lex.legacy;
    listItem = true;
    atTop = top;
    blk->list.add(mem, parseStmt());
    const Ast* st = blk->list.back();
    directives = str && st->kind == AstKind::ExprStmt && st->a->kind == AstKind::Str && !st->a->paren;
    if (directives && raw == "use strict")
      strict = st->a->flag = true;
    if (strict && octal)
      err("Octal escape sequences are not allowed in strict mode");
  }
}

Ast* Parser::parseFuncBody() {
  Ast* blk = mk(AstKind::Block);
  const bool prev = strict;
  const AllowIn in(*this);
  Jumps outer;
  std::swap(jumps, outer);
  expect('{');
  parseBody(blk, '}');
  std::swap(jumps, outer);
  strict = prev;
  expect('}');
  return blk;
}

AstStr Parser::eatPropName() {
  if (isPropName() || lex.kind == T_STR) {
    checkLegacy();
    const AstStr s = text(lex.text);
    lex.next();
    return s;
  }
  if (lex.kind == T_NUM) {
    checkLegacy();
    const AstStr s = text(JSRuntime::jsNumToStr(lex.num));
    lex.next();
    return s;
  }
  if (lex.kind == T_BIGINT) {
    const AstStr s = text(lex.text);
    lex.next();
    return s;
  }
  err("expected property name");
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parsePattern() {
  DepthScope ds(this);
  const AllowIn in(*this);
  if (match('[')) {
    Ast* p = mk(AstKind::ArrPat);
    while (lex.kind != ']' && lex.kind != T_EOF) {
      if (lex.kind == ',') {
        p->list.add(mem, nullptr);
        lex.next();
        continue;
      }
      if (match(T_DOT3)) {
        Ast* rp = mk(AstKind::RestPat);
        rp->a = parsePattern();
        p->list.add(mem, rp);
        break;
      }
      Ast* el = parsePattern();
      if (match('=')) {
        Ast* ap = mk(AstKind::AssignPat);
        ap->a = el;
        ap->b = parseAssign();
        nameAnon(ap->b, el->str);
        el = ap;
      }
      p->list.add(mem, el);
      if (!match(','))
        break;
    }
    expect(']');
    return p;
  }
  if (match('{')) {
    Ast* p = mk(AstKind::ObjPat);
    while (lex.kind != '}' && lex.kind != T_EOF) {
      ObjProp pr;
      if (match(T_DOT3)) {
        pr.isSpread = true;
        pr.val = parsePattern();
        extOf(p).props.add(mem, pr);
        break;
      }
      if (match('[')) {
        pr.keyExpr = parseAssign();
        expect(']');
        expect(':');
        pr.val = parsePattern();
      } else {
        const int kind = lex.kind;
        pr.key = eatPropName();
        if (match(':')) {
          pr.val = parsePattern();
        } else {
          keyIsName(kind, pr.key);
          checkBinding(pr.key);
          Ast* id = mk(AstKind::Ident);
          id->str = ident(pr.key);
          pr.val = id;
        }
        pr.key = memberName(pr.key);
      }
      if (match('=')) {
        Ast* ap = mk(AstKind::AssignPat);
        ap->a = pr.val;
        ap->b = parseAssign();
        nameAnon(ap->b, pr.val->str);
        pr.val = ap;
      }
      extOf(p).props.add(mem, pr);
      if (!match(','))
        break;
    }
    expect('}');
    return p;
  }
  Ast* id = mk(AstKind::Ident);
  id->str = ident(lex.text);
  if (lex.kind != T_ID && lex.kind != T_LET)
    expect(T_ID);
  checkBinding(id->str);
  lex.next();
  return id;
}

AstVec<Param> Parser::parseParamList() {
  const AllowIn in(*this);
  AstVec<Param> ps;
  const ParamPlace here = {(u32)lex.tokStart, lex.tokLine, lex.lineStart, lazyInner.size()};
  expect('(');
  while (lex.kind != ')' && lex.kind != T_EOF) {
    Param p;
    if (match(T_DOT3))
      p.isRest = true;
    if (lex.kind == '[' || lex.kind == '{') {
      p.pat = parsePattern();
    } else {
      p.name = ident(lex.text);
      if (lex.kind != T_ID && lex.kind != T_LET)
        expect(T_ID);
      checkBinding(p.name);
      lex.next();
    }
    if (!p.isRest && match('=')) {
      p.def = parseAssign();
      nameAnon(p.def, p.name);
    }
    ps.add(mem, p);
    if (p.isRest || !match(','))
      break;
  }
  expect(')');
  lastParams = here;
  return ps;
}

// Parses a body and drops the tree again, unless the compiler has to see it at once, see LazyScan
void Parser::parseLazyBody(Ast* fn, bool concise, bool withParams) {
  u32 off = (u32)lex.tokStart, line = lex.tokLine;
  size_t lineStart = lex.lineStart;
  if (auto it = lazyKnown.find(off); it != lazyKnown.end()) {
    skipKnownBody(fn, it->second);
    return;
  }
  const AstArena::Mark before = mem.at;
  const ParamPlace par = lastParams;
  const size_t innerSz = withParams ? par.inner : lazyInner.size();
  fn->a = parseBodyTree(concise);
  if (concise && lex.prevEnd - off < kSkipExpr)
    return;
  auto b = std::make_shared<LazyBody>();
  b->concise = concise;
  if ((b->withParams = withParams)) {
    b->parOff = par.off;
    b->parLine = par.line;
    b->parLineStart = par.lineStart;
  }
  ident({});
  b->names = lazyNames;
  if (!scanLazyBody(fn, *b))
    return;
  fn->a = nullptr;
  mem.at = before;
  b->off = off;
  b->line = line;
  b->lineStart = lineStart;
  b->end = (u32)lex.prevEnd;
  b->endLine = lex.prevLine;
  b->endLineStart = lex.prevLineStart;
  b->inner.assign(std::make_move_iterator(lazyInner.begin() + (ptrdiff_t)innerSz), std::make_move_iterator(lazyInner.end()));
  lazyInner.resize(innerSz);
  lazyInner.push_back(b);
  extOf(fn).lazy = &lazyKnown.emplace(off, std::move(b)).first->second;
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parseFunc(bool needName, bool isAsync, size_t srcStart, u32 sln, u32 scol) {
  Ast* fn = mk(AstKind::Func);
  const bool keep = std::exchange(keepBody, false);
  size_t st = srcStart != SIZE_MAX ? srcStart : lex.tokStart;
  fn->startLine = sln ? sln : lex.tokLine;
  fn->startCol = scol ? scol : lex.tokCol;
  fn->isAsync = isAsync;
  fn->isGen = match('*');
  bool prevA = inAsync, prevG = inGen;
  const Allowed outer = allowed;
  if (!needName) {  // the name of an expression is inside of it
    inAsync = fn->isAsync;
    inGen = fn->isGen;
    allowed.awaitName = true;
  }
  if (lex.kind == T_ID || lex.kind == T_LET) {
    fn->str = ident(lex.text);
    checkBinding(fn->str);
    lex.next();
  } else if (needName)
    err("expected function name");
  allowed = outer;
  inAsync = fn->isAsync;
  inGen = fn->isGen;
  const AllowIn in(*this);
  const Allowed prev = std::exchange(allowed, {true, true, false, false, true, true});
  fnDepth++;
  auto& parVec = extOf(fn).params;
  parVec = parseParamList();
  hostModule = false;
  for (const auto& par : parVec)
    hostModule |= par.name == "__import_meta";
  const bool inHost = std::exchange(inHostModule, inHostModule || hostModule);
  parseBodyOf(fn, keep);
  inHostModule = inHost;
  setFuncSource(fn, st, lex.prevEnd);
  fnDepth--;
  allowed = prev;
  inAsync = prevA;
  inGen = prevG;
  return fn;
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parseClass(bool needName, size_t srcStart) {
  Ast* cl = mk(AstKind::Class);
  cl->flag2 = hostScript;
  size_t st = srcStart != SIZE_MAX ? srcStart : lex.tokStart;
  if (lex.kind == T_ID) {
    cl->str = ident(lex.text);
    const bool prev = std::exchange(strict, true);
    checkBinding(cl->str);
    strict = prev;
    lex.next();
  } else if (needName)
    err("expected class name");
  const bool prevS = std::exchange(strict, true);
  if (match(T_EXTENDS))
    cl->a = parseUnary();
  expect('{');
  bool hasCtor = false;
  OnFrame<std::unordered_map<std::string, u8>> privates(rt);  // 1: getter, 2: setter, 3: anything else; 4: static
  while (lex.kind != '}' && lex.kind != T_EOF) {
    if (match(';'))
      continue;
    bool isStatic = false;
    if (lex.isWord("static")) {
      const LexState save = lex;
      lex.next();
      if (lex.kind == '{') {
        const ClassCode code(*this, true);
        Ast* blk = parseBlock();
        extOf(cl).methods.add(mem, MethodDef{AstStr(), nullptr, blk, true, 0, 2, false});
        continue;
      }
      if (lex.kind != '(' && lex.kind != '=' && lex.kind != ';' && lex.kind != '}')
        isStatic = true;
      else
        lex = save;
    }
    size_t mStart = lex.tokStart;
    bool mAsync = false;
    if (lex.isWord("async")) {
      const LexState save = lex;
      lex.next();
      if (!lex.hadNewline && lex.kind != '(' && lex.kind != '=' && lex.kind != ';' && lex.kind != '}')
        mAsync = true;
      else
        lex = save;
    }
    bool mGen = match('*');
    u8 accKind = 0;
    if (!mAsync && !mGen && (lex.isWord("get") || lex.isWord("set"))) {
      const LexState save = lex;
      u8 ak = lex.text == "get" ? 1 : 2;
      lex.next();
      if (lex.kind != '(' && lex.kind != '=' && lex.kind != ';' && lex.kind != '}' && lex.kind != '*')
        accKind = ak;
      else
        lex = save;
    }
    Ast* keyExpr = nullptr;
    AstStr mname;
    bool isPrivate = false;
    if (lex.kind == T_PRIV_ID) {
      mname = text(lex.text);
      isPrivate = true;
      lex.next();
    } else if (match('[')) {
      keyExpr = parseAssign();
      expect(']');
    } else {
      mname = eatPropName();
    }
    const bool field = !mAsync && !mGen && accKind == 0 && lex.kind != '(';
    if (isPrivate) {
      const u8 kind = (u8)((accKind ? accKind : 3) | (isStatic ? 4 : 0));
      const auto [it, added] = privates.emplace(mname, kind);
      if (!added && ((it->second & kind & 3) || ((it->second ^ kind) & 4)))
        fail("Identifier '" + mname.s() + "' has already been declared");
      it->second |= kind;
      if (mname == "#constructor")
        fail("Classes may not have a private field named '#constructor'");
    } else if (!keyExpr && isStatic && mname == "prototype") {
      fail("Classes may not have a static property named 'prototype'");
    } else if (!keyExpr && mname == "constructor" && (field || !isStatic)) {
      if (field || accKind || mGen || mAsync)
        fail(field     ? "Classes may not have a field named 'constructor'"
             : accKind ? "Class constructor may not be an accessor"
             : mGen    ? "Class constructor may not be a generator"
                       : "Class constructor may not be an async method");
      if (std::exchange(hasCtor, true))
        fail("A class may only have one constructor");
    }
    if (field) {
      // Class field: [static] (#name | name | [expr]) [= init] [;]
      Ast* init = nullptr;
      if (match('=')) {
        const ClassCode code(*this, false);
        init = parseAssign();
      }
      eatSemi();
      if (!keyExpr)
        nameAnon(init, mname);
      extOf(cl).methods.add(mem, MethodDef{isPrivate || keyExpr ? AstStr(mname) : memberName(mname), keyExpr, init, isStatic, 0, 1, isPrivate});
      continue;
    }
    Ast* fn = mk(AstKind::Func);
    fn->startLine = lex.tokLine;
    fn->startCol = lex.tokCol;
    fn->isAsync = mAsync;
    fn->isGen = mGen;
    if (!isStatic && !isPrivate && !keyExpr && accKind == 0 && mname == "constructor") {
      fn->str = cl->str;
    } else {
      fn->flag2 = true;
      std::string prefix = cl->str.empty() ? "" : cl->str.s() + ".";
      fn->str = text(prefix + (accKind == 1 ? "get " : accKind == 2 ? "set "
                                                                    : "") +
                     (keyExpr ? std::string("<method>") : mname.s()));
      extOf(fn).nameOff = (u32)(keyExpr ? fn->str.size() : prefix.size());
    }
    bool prevA = inAsync, prevG = inGen;
    const Allowed prev = allowed;
    allowed = {true, true, true, cl->a && !isStatic && !isPrivate && !keyExpr && mname == "constructor", true, true};
    inAsync = mAsync;
    inGen = mGen;
    fnDepth++;
    if (accKind == 1) {
      expect('(');
      expect(')');
    } else if (accKind == 2) {
      expect('(');
      if (lex.kind == ')' || lex.kind == T_DOT3)
        err("Setter must have exactly one formal parameter");
      Param p;
      if (lex.kind == '[' || lex.kind == '{')
        p.pat = parsePattern();
      else {
        p.name = ident(lex.text);
        checkBinding(p.name);
        expect(T_ID);
      }
      if (match('=')) {
        p.def = parseAssign();
        nameAnon(p.def, p.name);
      }
      extOf(fn).params.add(mem, p);
      expect(')');
    } else {
      extOf(fn).params = parseParamList();
    }
    parseBodyOf(fn, !fn->flag2, accKind != 2);
    size_t mEnd = lex.prevEnd;
    setFuncSource(fn, mStart, mEnd);
    fnDepth--;
    allowed = prev;
    inAsync = prevA;
    inGen = prevG;
    extOf(cl).methods.add(mem, MethodDef{isPrivate || keyExpr ? AstStr(mname) : memberName(mname), keyExpr, fn, isStatic, accKind, 0, isPrivate});
  }
  strict = prevS;
  expect('}');
  setFuncSource(cl, st, lex.prevEnd);
  extOf(cl).evaluatedOften = !privates.empty() && (fnDepth || loopDepth);
  return cl;
}

Ast* Parser::parseVarDecl(bool eatS, int forceOp) {
  Ast* n = mk(AstKind::VarDecl);
  n->op = forceOp ? forceOp : lex.kind;  // T_LET, T_CONST, T_VAR, T_USING, T_AWAIT_USING
  if (!forceOp)
    lex.next();
  do {
    VarItem vi = parseVarTarget(n->op);
    parseVarInit(n, vi);
  } while (match(','));
  if (eatS)
    eatSemi();
  return n;
}

VarItem Parser::parseVarTarget(int op) {
  VarItem vi;
  if ((lex.kind == '[' || lex.kind == '{') && op != T_USING && op != T_AWAIT_USING) {
    vi.pat = parsePattern();
    if (op != T_VAR && bindsLet(vi.pat))
      fail("let is disallowed as a lexically bound name");
  } else if (lex.kind == T_ID || lex.kind == T_LET) {
    vi.name = ident(lex.text);
    lex.next();
    checkBinding(vi.name);
    if (op != T_VAR && vi.name == "let")
      fail("let is disallowed as a lexically bound name");
  } else {
    expect(T_ID);
  }
  return vi;
}

// from "address" with { type: "json" }; `assert` is the old form
void Parser::parseImportSource(Ast* n) {
  if (lex.kind != T_STR)
    err("expected module path string");
  ImportSource& from = importSources[n];
  from.pos = (u32)lex.tokStart;
  n->str = ident(lex.text);
  n->num = 1;  // the address may be empty
  lex.next();
  if (lex.kind != T_ID || (lex.text != "with" && (lex.text != "assert" || lex.hadNewline)))
    return;
  lex.next();
  expect('{');
  while (lex.kind != '}') {
    std::string key = eatPropName();
    expect(':');
    if (lex.kind != T_STR)
      err("unexpected token");
    for (const auto& a : from.attributes)
      if (a.first == key)
        err("Import attributes has a duplicate key");
    from.attributes.push_back({std::move(key), std::string(lex.text)});
    lex.next();
    if (!match(','))
      break;
  }
  expect('}');
}

// * as name, { a, b as c }
void Parser::parseImportNames(Ast* n) {
  const u32 pos = (u32)lex.tokStart;
  if (match('*')) {
    if (!lex.isWord("as"))
      err("unexpected token");
    lex.next();
    importsOf(n).push_back(ImportSpec{"*", importLocal(), false, true, pos});
    return;
  }
  expect('{');
  while (lex.kind != '}') {
    const u32 at = (u32)lex.tokStart;
    const int kind = lex.kind;
    std::string imp = eatPropName(), loc = imp;
    if (lex.isWord("as")) {
      lex.next();
      loc = importLocal();
    } else if (kind != T_ID && kind != T_OF && kind != T_UNDEF)
      err("unexpected token");
    importsOf(n).push_back(ImportSpec{imp, loc, false, false, at});
    if (!match(','))
      break;
  }
  expect('}');
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parseImport() {
  Ast* n = mk(AstKind::Import);
  if (lex.kind != T_STR) {
    if (lex.kind == T_ID && (lex.text == "defer" || lex.text == "source")) {
      const LexState sv = lex;
      lex.next();
      if (lex.kind != '*' && (lex.kind != T_ID || lex.text == "from"))
        lex = sv;
    }
    bool more = true;
    if (lex.kind != '*' && lex.kind != '{') {
      const u32 pos = (u32)lex.tokStart;
      importsOf(n).push_back(ImportSpec{"default", importLocal(), true, false, pos});
      more = match(',');
    }
    if (more)
      parseImportNames(n);
    eatFrom();
  }
  parseImportSource(n);
  eatSemi();
  return n;
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parseExport() {
  Ast* n = mk(AstKind::Export);
  if (match(T_DEFAULT)) {
    n->flag = true;   // default export
    n->flag2 = true;  // of a declaration
    size_t fStart = lex.tokStart;
    const LexState save = lex;
    if (match(T_FN))
      n->a = parseFunc(false, false, fStart);
    else if (match(T_CLASS))
      n->a = parseClass(false, fStart);
    else if (lex.isWord("async") && (lex.next(), !lex.hadNewline && match(T_FN)))
      n->a = parseFunc(false, true, fStart);
    else {
      lex = save;
      n->flag2 = false;
      n->a = parseAssign();
      eatSemi();
    }
    nameAnon(n->a, text("default"));
    return n;
  }
  if (match('*')) {
    if (lex.isWord("as")) {
      lex.next();
      extOf(n).str2 = eatPropName();
    }
    eatFrom();
    parseImportSource(n);
    importSources[n].star = true;
    eatSemi();
    return n;
  }
  if (match('{')) {
    int notName = 0;
    while (lex.kind != '}') {
      const u32 pos = (u32)lex.tokStart;
      if (lex.kind != T_ID && lex.kind != T_OF && lex.kind != T_UNDEF)
        notName = lex.kind;
      std::string loc = eatPropName(), exp = loc;
      if (lex.isWord("as")) {
        lex.next();
        exp = eatPropName();
      }
      importsOf(n).push_back(ImportSpec{exp, loc, false, false, pos});
      if (!match(','))
        break;
    }
    expect('}');
    if (lex.isWord("from")) {
      lex.next();
      parseImportSource(n);
    } else if (notName)
      err("unexpected token");
    eatSemi();
    return n;
  }
  if (lex.kind == T_LET || lex.kind == T_CONST || lex.kind == T_VAR) {
    n->a = parseVarDecl(true);
    return n;
  }
  size_t fStart = lex.tokStart;
  if (match(T_FN)) {
    n->a = parseFunc(true, false, fStart);
    return n;
  }
  if (lex.isWord("async")) {
    const LexState save = lex;
    lex.next();
    if (!lex.hadNewline && match(T_FN)) {
      n->a = parseFunc(true, true, fStart);
      return n;
    }
    lex = save;
  }
  if (match(T_CLASS)) {
    n->a = parseClass(true, fStart);
    return n;
  }
  err("unexpected token");
}

Ast* Parser::parseSubStmt(Sub where) {
  if (lex.kind == T_LET) {
    const LexState save = lex;
    if (lex.next() == '[')
      fail("Lexical declaration cannot appear in a single-statement context");
    lex = save;
  }
  Ast* s = parseStmt();
  if (s->kind == AstKind::Class || (s->kind == AstKind::VarDecl && s->op != T_VAR) ||
      (s->kind == AstKind::Func && (s->isAsync || s->isGen)))
    fail("Lexical declaration cannot appear in a single-statement context");
  const Ast* f = s;
  while (f->kind == AstKind::Labeled && where != Sub::Label)
    f = f->a;
  if (f->kind == AstKind::Func && (where == Sub::Loop || f != s || strict))
    fail("In strict mode code, functions can only be declared at top level or inside a block.");
  if (s->kind == AstKind::Func && where == Sub::If) {  // ECMA-262 B.3.3: as if it were in a block
    Ast* blk = mk(AstKind::Block);
    blk->list.add(mem, s);
    return blk;
  }
  return s;
}

void Parser::checkJump(const Ast* n) {
  const bool cont = n->kind == AstKind::Continue;
  bool ok = n->str.empty() && (jumps.loops || (!cont && jumps.switches)), known = false;
  for (const Label& l : jumps.labels)
    if (!n->str.empty() && l.name == n->str) {
      known = true;
      ok = !cont || l.loop;
    }
  if (!ok)
    fail(n->str.empty() ? (cont ? "Illegal continue statement: no surrounding iteration statement" : "Illegal break statement")
         : known        ? "Illegal continue statement: '" + n->str.s() + "' does not denote an iteration statement"
                        : "Undefined label '" + n->str.s() + "'");
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parseStmt() {
  DepthScope ds(this);
  const bool inList = std::exchange(listItem, false), top = std::exchange(atTop, false);
  const bool noUsing = std::exchange(caseItem, false) || (top && (inEval || !lex.module));
  const size_t own = std::exchange(ownLabels, 0);
  const bool loop = lex.kind == T_FOR || lex.kind == T_WHILE || lex.kind == T_DO;
  const LoopScope inLoop(*this, loop);
  if (loop)
    for (size_t i = jumps.labels.size() - own; i < jumps.labels.size(); i++)
      jumps.labels[i].loop = true;
  if (lex.kind == '{')
    return parseBlock();
  if (match(';'))
    return mk(AstKind::Block);
  if (lex.kind == T_IMPORT) {
    const LexState save = lex;
    lex.next();
    if (lex.kind != '(' && lex.kind != '.') {
      if (!top || inEval)
        fail("Cannot use import statement outside a module");
      return parseImport();
    }
    lex = save;
  }
  if (lex.kind == T_EXPORT) {
    if (!top || inEval)
      err("unexpected token");
    lex.next();
    return parseExport();
  }
  if (lex.kind == T_CONST || lex.kind == T_VAR)
    return parseVarDecl(true);
  if (lex.kind == T_LET) {
    const LexState save = lex;
    lex.next();
    const bool isDecl = (inList || !lex.hadNewline) && (lex.kind == T_ID || lex.kind == T_LET || lex.kind == '[' || lex.kind == '{');
    lex = save;
    if (isDecl)
      return parseVarDecl(true);
  }
  if (lex.kind == T_DEBUGGER) {
    lex.next();
    if (lex.kind != ';' && lex.kind != '}' && lex.kind != T_EOF && !lex.hadNewline)
      err("expected ';' after 'debugger'");
    eatSemi();
    return mk(AstKind::Block);
  }
  if (lex.isWord("using")) {
    const LexState save = lex;
    lex.next();
    if (!lex.hadNewline && lex.kind == T_ID && noUsing)
      fail("Using declaration cannot appear in the bare case statement or at the top level of a script.");
    if (!lex.hadNewline && lex.kind == T_ID)
      return parseVarDecl(true, T_USING);
    lex = save;
  }
  if (allowAwait() && lex.isWord("await")) {
    const LexState save = lex;
    lex.next();
    if (!lex.hadNewline && lex.isWord("using")) {
      lex.next();
      if (!lex.hadNewline && lex.kind == T_ID && noUsing)
        fail("Await using declaration cannot appear in the bare case statement or at the top level of a script.");
      if (!lex.hadNewline && lex.kind == T_ID)
        return parseVarDecl(true, T_AWAIT_USING);
    }
    lex = save;
  }
  if (lex.kind == T_FN) {
    size_t st = lex.tokStart;
    lex.next();
    return parseFunc(true, false, st);
  }
  if (lex.isWord("async")) {
    const LexState save = lex;
    size_t st = lex.tokStart;
    lex.next();
    if (!lex.hadNewline && match(T_FN))
      return parseFunc(true, true, st);
    lex = save;
  }
  if (lex.kind == T_CLASS) {
    size_t st = lex.tokStart;
    lex.next();
    return parseClass(true, st);
  }
  if (lex.kind == T_RET && !allowed.ret)
    fail("Illegal return statement");
  if (match(T_RET)) {
    Ast* n = mk(AstKind::Return);
    if (lex.kind != ';' && lex.kind != '}' && lex.kind != T_EOF && !lex.hadNewline)
      n->a = parseExpr();
    eatSemi();
    return n;
  }
  if (const size_t at = lex.tokStart; match(T_THROW)) {
    if (lex.hadNewline)
      err("Illegal newline after throw");
    Ast* n = mk(AstKind::Throw, at);
    n->a = parseExpr();
    eatSemi();
    return n;
  }
  if (match(T_BREAK)) {
    Ast* n = mk(AstKind::Break);
    if (!lex.hadNewline && lex.kind == T_ID) {
      n->str = ident(lex.text);
      lex.next();
    }
    checkJump(n);
    eatSemi();
    return n;
  }
  if (match(T_CONT)) {
    Ast* n = mk(AstKind::Continue);
    if (!lex.hadNewline && lex.kind == T_ID) {
      n->str = ident(lex.text);
      lex.next();
    }
    checkJump(n);
    eatSemi();
    return n;
  }
  if (lex.isWord("with")) {
    const LexState save = lex;
    lex.next();
    if (match('(')) {
      if (strict)
        fail("Strict mode code may not include a with statement");
      Ast* n = mk(AstKind::With);
      n->a = parseExpr();
      expect(')');
      n->b = parseSubStmt();
      return n;
    }
    lex = save;
  }
  if (lex.kind == T_ID || lex.kind == T_LET) {
    const LexState save = lex;
    std::string lbl(lex.text);
    lex.next();
    if (match(':')) {
      Ast* n = mk(AstKind::Labeled);
      checkName(lbl);
      for (const Label& l : jumps.labels)
        if (l.name == lbl)
          fail("Label '" + lbl + "' has already been declared");
      jumps.labels.push_back({lbl, false});
      ownLabels = own + 1;
      n->str = ident(lbl);
      n->a = parseSubStmt(Sub::Label);
      jumps.labels.pop_back();
      return n;
    }
    lex = save;
  }
  if (match(T_IF)) {
    Ast* n = mk(AstKind::If);
    expect('(');
    n->a = parseExpr();
    expect(')');
    n->b = parseSubStmt(Sub::If);
    Ast* tail = n;
    while (match(T_ELSE)) {
      if (match(T_IF)) {
        Ast* next = mk(AstKind::If);
        expect('(');
        next->a = parseExpr();
        expect(')');
        next->b = parseSubStmt(Sub::If);
        tail->c = next;
        tail = next;
      } else {
        tail->c = parseSubStmt(Sub::If);
        break;
      }
    }
    return n;
  }
  if (match(T_WHILE)) {
    Ast* n = mk(AstKind::While);
    expect('(');
    n->a = parseExpr();
    expect(')');
    n->b = parseLoopBody();
    return n;
  }
  if (match(T_DO)) {
    Ast* n = mk(AstKind::DoWhile);
    n->b = parseLoopBody();
    expect(T_WHILE);
    expect('(');
    n->a = parseExpr();
    expect(')');
    match(';');
    return n;
  }
  if (match(T_FOR)) {
    bool isForAwait = false;
    if (allowAwait() && lex.isWord("await")) {
      isForAwait = true;
      lex.next();
    }
    expect('(');
    // Detect for..of / for..in (including destructuring patterns and using / await using!)
    int usingDecl = 0;
    const LexState forSave = lex;
    if (lex.isWord("using")) {
      lex.next();
      if (!lex.hadNewline && lex.kind == T_ID)
        usingDecl = T_USING;
      else
        lex = forSave;
    } else if (allowAwait() && lex.isWord("await")) {
      lex.next();
      if (!lex.hadNewline && lex.isWord("using")) {
        lex.next();
        if (!lex.hadNewline && lex.kind == T_ID)
          usingDecl = T_AWAIT_USING;
      }
      if (!usingDecl)
        lex = forSave;
    }
    if (usingDecl) {
      const LexState afterUsing = lex;
      std::string vname(lex.text);
      lex.next();
      if (lex.isWord("of")) {
        lex.next();
        Ast* n = mk(AstKind::ForOf);
        n->op = usingDecl;
        n->flag = isForAwait;
        n->str = ident(vname);
        n->a = parseAssign();
        expect(')');
        n->b = parseLoopBody();
        return n;
      }
      if (!isForAwait && lex.kind == '=') {
        lex = afterUsing;
        Ast* n = mk(AstKind::For);
        n->a = parseVarDecl(false, usingDecl);
        expect(';');
        if (lex.kind != ';')
          n->b = parseExpr();
        expect(';');
        if (lex.kind != ')')
          n->c = parseExpr();
        expect(')');
        n->d = parseLoopBody();
        return n;
      }
      lex = forSave;
    }
    bool isDecl = lex.kind == T_CONST || lex.kind == T_VAR;
    if (lex.kind == T_LET) {
      const LexState save = lex;
      const int k = lex.next();
      isDecl = k == T_ID || k == T_LET || k == '[' || k == '{';
      lex = save;
    }
    Ast *decl = nullptr, *head = nullptr;
    VarItem item;
    const bool outerCover = std::exchange(cover, false);
    const bool isLet = lex.kind == T_LET;
    const bool isAsync = !isForAwait && lex.isWord("async");
    noIn = true;
    if (isDecl) {
      decl = mk(AstKind::VarDecl);
      decl->op = lex.kind;
      lex.next();
      item = parseVarTarget(decl->op);
      // ECMA-262 B.3.5: for (var a = 1 in b)
      if (decl->op == T_VAR && !item.pat && match('=')) {
        item.init = parseAssign();
        nameAnon(item.init, item.name);
      }
    } else if (lex.kind != ';') {
      head = parseAssign(true);
    }
    const bool isOf = lex.isWord("of");
    if ((isOf && (head || (decl && !item.init))) || (lex.kind == T_IN && (head || (decl && (!item.init || !strict))))) {
      if (head) {
        if (isOf && (isLet || (isAsync && head->kind == AstKind::Ident && !head->paren)))
          fail(isLet ? "The left-hand side of a for-of loop may not be 'let'." : "The left-hand side of a for-of loop may not be 'async'.");
        checkAssigned(head, true);
      }
      if (cover)
        fail("Invalid shorthand property initializer");
      cover = outerCover;
      noIn = false;
      if (isForAwait && !isOf)
        err("'for await' requires 'of'");
      lex.next();
      Ast* n = mk(isOf ? AstKind::ForOf : AstKind::ForIn);
      n->op = decl ? decl->op : 0;
      n->flag = isForAwait;
      if (decl) {
        n->str = item.name;
        n->c = item.pat;
        n->d = item.init;
      } else if (head->kind == AstKind::Ident) {
        n->str = head->str;
      } else {
        n->c = head;
      }
      n->a = isOf ? parseAssign() : parseExpr();
      expect(')');
      n->b = parseLoopBody();
      return n;
    }
    if (isForAwait)
      err("'for await' requires 'of'");
    if (cover)
      fail("Invalid shorthand property initializer");
    cover = outerCover;
    Ast* n = mk(AstKind::For);
    if (decl) {
      parseVarInit(decl, item);
      while (match(',')) {
        item = parseVarTarget(decl->op);
        parseVarInit(decl, item);
      }
      n->a = decl;
    } else if (head) {
      n->a = parseSeq(head);
    }
    noIn = false;
    expect(';');
    if (lex.kind != ';')
      n->b = parseExpr();
    expect(';');
    if (lex.kind != ')')
      n->c = parseExpr();
    expect(')');
    n->d = parseLoopBody();
    return n;
  }
  if (match(T_SWITCH)) {
    Ast* n = mk(AstKind::Switch);
    expect('(');
    n->a = parseExpr();
    expect(')');
    expect('{');
    jumps.switches++;
    while (lex.kind != '}' && lex.kind != T_EOF) {
      Ast* cs = mk(AstKind::Case);
      if (match(T_CASE)) {
        cs->a = parseExpr();
        expect(':');
      } else if (match(T_DEFAULT)) {
        for (const Ast* other : n->list)
          if (other->flag)
            fail("More than one default clause in switch statement");
        cs->flag = true;
        expect(':');
      } else
        err("expected case or default");
      while (lex.kind != T_CASE && lex.kind != T_DEFAULT && lex.kind != '}' && lex.kind != T_EOF) {
        listItem = caseItem = true;
        cs->list.add(mem, parseStmt());
      }
      n->list.add(mem, cs);
    }
    jumps.switches--;
    expect('}');
    return n;
  }
  if (match(T_TRY)) {
    Ast* n = mk(AstKind::Try);
    n->a = parseBlock();
    if (match(T_CATCH)) {
      if (match('(')) {
        if (lex.kind == '[' || lex.kind == '{') {
          n->d = parsePattern();
        } else {
          n->str = ident(lex.text);
          if (lex.kind == T_ID || lex.kind == T_LET)
            lex.next();
          else
            expect(T_ID);
        }
        expect(')');
      }
      n->b = parseBlock();
    }
    if (match(T_FINALLY))
      n->c = parseBlock();
    if (!n->b && !n->c)
      fail("Missing catch or finally after try");
    return n;
  }
  Ast* e = mk(AstKind::ExprStmt);
  e->a = parseExpr();
  eatSemi();
  return e;
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parseArrow(bool isAsync, size_t st, u32 line, u32 col, const std::string* name) {
  Ast* fn = mk(AstKind::Func);
  fn->startLine = line;
  fn->startCol = col;
  fn->flag = true;  // isArrow
  fn->isAsync = isAsync;
  fn->str = text("<arrow>");
  extOf(fn).nameOff = (u32)fn->str.size();
  bool prevA = inAsync, prevG = inGen;
  inAsync |= isAsync;
  fnDepth++;
  if (name) {
    checkBinding(*name);
    extOf(fn).params.add(mem, Param{ident(*name), nullptr, nullptr, false});
  } else
    extOf(fn).params = parseParamList();
  if (lex.hadNewline)
    fail("Unexpected token '=>'");
  expect(T_ARROW);
  for (const auto& par : fn->params())
    if (suspends(par.def) || suspends(par.pat))
      fail("Yield or await expression not allowed in formal parameter");
  inAsync = isAsync;
  inGen = false;
  const bool prevRet = std::exchange(allowed.ret, true);
  parseBodyOf(fn, st == arrowCalled);
  allowed.ret = prevRet;
  size_t en = lex.prevEnd;
  setFuncSource(fn, st, en);
  fnDepth--;
  inAsync = prevA;
  inGen = prevG;
  return fn;
}

// `inLiteral`: the value of an array or object literal, which can turn out to be a pattern
Ast* Parser::parseAssign(bool inLiteral) {
  DepthScope ds(this);
  const bool outer = std::exchange(cover, false);
  struct AssignFrame {
    bool isTernary;
    int op;
    Ast* a;
    Ast* b;
    size_t pos;
  };
  OnFrame<std::vector<AssignFrame>> frames(rt);
  Ast* cur = nullptr;
  for (;;) {
    const size_t start = lex.tokStart;
    const u32 line = lex.tokLine, col = lex.tokCol;
    if (inGen && lex.isWord("yield")) {
      const size_t at = lex.tokStart;
      lex.next();
      Ast* n = mk(AstKind::Yield, at);
      if (!lex.hadNewline && match('*')) {
        n->flag = true;  // yield*
        n->a = parseAssign();
      } else if (!lex.hadNewline && lex.kind != ';' && lex.kind != '}' && lex.kind != ')' &&
                 lex.kind != ']' && lex.kind != ',' && lex.kind != ':' && lex.kind != T_EOF) {
        n->a = parseAssign();
      }
      cur = n;
      break;
    }
    // ECMA-262 CoverParenthesizedExpressionAndArrowParameterList: read as an expression first
    std::optional<LexState> paren;
    const bool isAsync = lex.isWord("async");
    if (isAsync) {
      const LexState save = lex;
      lex.next();
      if (!lex.hadNewline && (lex.kind == T_ID || lex.kind == T_LET)) {
        const std::string name(lex.text);
        if (lex.next() == T_ARROW && !lex.hadNewline) {
          cur = parseArrow(true, start, line, col, &name);
          break;
        }
      } else if (!lex.hadNewline && lex.kind == '(') {
        paren = lex;
      }
      lex = save;
    } else if (lex.kind == '(') {
      paren = lex;
    }
    if (paren) {
      if (arrows.count(paren->tokStart)) {
        lex = *paren;
        cur = parseArrow(isAsync, start, line, col);
        break;
      }
      arrowFrom = paren->tokStart;
    }
    Ast* lhs = parseBin(1);
    if (lex.kind == T_ARROW && !lex.hadNewline) {
      if (paren && arrowSeen == paren->tokStart) {
        cover = false;
        lex = *paren;
        cur = parseArrow(isAsync, start, line, col);
        break;
      }
      if (lhs->kind == AstKind::Ident && !lhs->paren && !paren) {
        const std::string name = lhs->str;
        cur = parseArrow(false, start, line, col, &name);
        break;
      }
    }
    if (match('?')) {
      Ast* thenE;
      {
        const AllowIn in(*this);
        thenE = parseAssign();
      }
      expect(':');
      frames.push_back({true, 0, lhs, thenE, lhs->pos});
      continue;
    }
    if (isAssignOp(lex.kind)) {
      int op = lex.kind;
      const size_t at = lex.tokStart;
      if (op == '=')
        checkAssigned(lhs, true);
      else
        checkTarget(lhs, op != T_ANDANDEQ && op != T_OROREQ && op != T_NULLISHEQ);
      lex.next();
      frames.push_back({false, op, lhs, nullptr, at});
      continue;
    }
    cur = lhs;
    break;
  }
  while (!frames.empty()) {
    const AssignFrame& f = frames.back();
    Ast* n = mk(f.isTernary ? AstKind::Ternary : AstKind::Assign, f.pos);
    if (f.isTernary) {
      n->a = f.a;
      n->b = f.b;
      n->c = cur;
    } else {
      n->op = f.op;
      n->a = f.a;
      n->b = cur;
      if (f.a->kind == AstKind::Ident && (f.op == '=' || f.op == T_ANDANDEQ || f.op == T_OROREQ || f.op == T_NULLISHEQ))
        nameAnon(cur, f.a->str);
    }
    cur = n;
    frames.pop_back();
  }
  if (!cover)
    cover = outer;
  else if (!inLiteral)
    fail("Invalid shorthand property initializer");
  return cur;
}

int Parser::binPrec(int k, bool& rightAssoc) {
  rightAssoc = false;
  switch (k) {
  case T_NULLISH: return 1;
  case T_OROR: return 2;
  case T_ANDAND: return 3;
  case '|': return 4;
  case '^': return 5;
  case '&': return 6;
  case T_EQ:
  case T_NE:
  case T_SEQ:
  case T_SNE: return 7;
  case '<':
  case T_LE:
  case '>':
  case T_GE:
  case T_INSTANCEOF:
  case T_IN: return 8;
  case T_SHL:
  case T_SHR:
  case T_USHR: return 9;
  case '+':
  case '-': return 10;
  case '*':
  case '/':
  case '%': return 11;
  case T_POW: rightAssoc = true; return 12;
  default: return 0;
  }
}

Ast* Parser::parseBin(int minP) {
  Ast* lhs = parseUnary();
  for (;;) {
    bool ra = false;
    int k = lex.kind, p = binPrec(k, ra);
    if (p < minP || (k == T_IN && noIn))
      break;
    if (lhs->kind == AstKind::PrivIdent && (k != T_IN || lhs->paren))
      err("private identifier is only valid on left-hand side of 'in'");
    if (ra) {
      OnFrame<std::vector<Ast*>> powChain(rt);
      OnFrame<std::vector<size_t>> powPos(rt);
      powChain.push_back(lhs);
      while (lex.kind == k) {
        if (const Ast* base = powChain.back(); (base->kind == AstKind::Unary || base->kind == AstKind::Await) && !base->paren)
          fail("Unary operator used immediately before exponentiation expression. Parenthesis must be used to disambiguate operator precedence");
        powPos.push_back(lex.tokStart);
        lex.next();
        Ast* r = parseUnary();
        if (r->kind == AstKind::PrivIdent)
          err("unexpected private identifier");
        powChain.push_back(r);
      }
      Ast* acc = powChain.back();
      for (int i = (int)powChain.size() - 2; i >= 0; i--) {
        Ast* n = mk(AstKind::Binary, powPos[(size_t)i]);
        n->op = k;
        n->a = powChain[(size_t)i];
        n->b = acc;
        acc = n;
      }
      lhs = acc;
      continue;
    }
    const size_t opPos = lex.tokStart;
    lex.next();
    Ast* rhs = parseBin(p + 1);
    if (rhs->kind == AstKind::PrivIdent)
      err("unexpected private identifier");
    if (k == T_NULLISH) {
      if ((lhs->kind == AstKind::Logical && !lhs->paren && lhs->op != T_NULLISH) ||
          (rhs->kind == AstKind::Logical && !rhs->paren && rhs->op != T_NULLISH))
        err("cannot mix nullish coalescing with logical OR/AND without parentheses");
    } else if (k == T_OROR || k == T_ANDAND) {
      if ((lhs->kind == AstKind::Logical && !lhs->paren && lhs->op == T_NULLISH) ||
          (rhs->kind == AstKind::Logical && !rhs->paren && rhs->op == T_NULLISH))
        err("cannot mix nullish coalescing with logical OR/AND without parentheses");
    }
    Ast* n = mk((k == T_OROR || k == T_ANDAND || k == T_NULLISH) ? AstKind::Logical : AstKind::Binary, opPos);
    n->op = k;
    n->a = lhs;
    n->b = rhs;
    lhs = n;
  }
  return lhs;
}

Ast* Parser::parseUnary() {
  struct UnaryOp {
    AstKind kind;
    int op;
    size_t pos;
  };
  OnFrame<std::vector<UnaryOp>> ops(rt);
  for (;;) {
    int k = lex.kind;
    const size_t at = lex.tokStart;
    if (k == T_PRIV_ID && ops.empty()) {
      Ast* n = mk(AstKind::PrivIdent);
      n->str = ident(lex.text);
      lex.next();
      return n;
    }
    if (allowAwait() && lex.isWord("await")) {
      const LexState save = lex;
      lex.next();
      if (inAsync || (lex.kind != '=' && lex.kind != ';' && lex.kind != ',' && lex.kind != ')' &&
                      lex.kind != ']' && lex.kind != '}' && lex.kind != ':' && lex.kind != T_EOF)) {
        ops.push_back({AstKind::Await, 0, at});
        continue;
      }
      lex = save;
    }
    if (k == '-' || k == '+' || k == '!' || k == '~' || k == T_TYPEOF || k == T_DELETE || k == T_VOID) {
      lex.next();
      ops.push_back({AstKind::Unary, k, at});
      continue;
    }
    if (k == T_INC || k == T_DEC) {
      lex.next();
      ops.push_back({AstKind::Update, k, at});
      continue;
    }
    break;
  }
  Ast* cur = parsePostfix();
  for (int i = (int)ops.size() - 1; i >= 0; i--) {
    Ast* n = mk(ops[(size_t)i].kind, ops[(size_t)i].pos);
    n->op = ops[(size_t)i].op;
    if (ops[(size_t)i].kind == AstKind::Update) {
      n->flag = true;  // prefix
      checkTarget(cur, true, "Invalid left-hand side expression in prefix operation");
    }
    n->a = cur;
    cur = n;
  }
  return cur;
}

void Parser::parseArgList(AstVec<Ast*>& out, bool inLiteral) {
  expect('(');
  while (lex.kind != ')' && lex.kind != T_EOF) {
    if (match(T_DOT3)) {
      Ast* sp = mk(AstKind::Spread);
      sp->a = parseAssign(inLiteral);
      out.add(mem, sp);
    } else
      out.add(mem, parseAssign(inLiteral));
    if (!match(','))
      break;
  }
  expect(')');
}

Ast* Parser::parseTaggedTemplate(Ast* tag) {
  sawTagged = true;
  Ast* tt = mk(AstKind::TaggedTemplate);
  tt->a = tag;
  AstExtra& ex = extOf(tt);
  if (lex.kind == T_TPL_FULL) {
    ex.strList.add(mem, text(lex.text));
    ex.notCooked.add(mem, lex.badEscape);
    ex.rawList.add(mem, text(lex.rawText));
    lex.next();
  } else {
    ex.strList.add(mem, text(lex.text));
    ex.notCooked.add(mem, lex.badEscape);
    ex.rawList.add(mem, text(lex.rawText));
    lex.next();
    for (;;) {
      tt->list.add(mem, parseExpr());
      if (lex.kind != '}')
        err("expected '}' in tagged template literal");
      int tk = lex.scanTemplateTail();
      ex.strList.add(mem, text(lex.text));
      ex.notCooked.add(mem, lex.badEscape);
      ex.rawList.add(mem, text(lex.rawText));
      lex.next();
      if (tk == T_TPL_TAIL)
        break;
    }
  }
  return tt;
}

Ast* Parser::parseNewCallee() {
  Ast* callee = (lex.kind == T_NEW) ? parseNew() : parsePrimary();
  if (callee->kind == AstKind::DynImport && !callee->paren)
    fail("Cannot use new with import");
  while (lex.kind == '.' || lex.kind == '[' || lex.kind == T_TPL_FULL || lex.kind == T_TPL_HEAD) {
    if (match('.')) {
      Ast* m = mk(AstKind::Member);
      m->a = callee;
      if (lex.kind == T_PRIV_ID) {
        if (callee->kind == AstKind::Super)
          fail("Unexpected private field");
        m->flag2 = true;
        m->str = text(lex.text);
        lex.next();
      } else {
        m->str = memberName(eatPropName());
      }
      callee = m;
    } else if (match('[')) {
      Ast* idx = mk(AstKind::Index);
      idx->a = callee;
      idx->b = parseExpr();
      expect(']');
      callee = idx;
    } else {
      callee = parseTaggedTemplate(callee);
    }
  }
  return callee;
}

Ast* Parser::parseNew() {
  DepthScope ds(this);
  const size_t at = lex.tokStart;
  expect(T_NEW);
  const size_t start = lex.tokStart;
  if (match('.')) {
    if (!lex.isWord("target"))
      err("expected 'target' after 'new.'");
    if (!allowed.newTarget)
      fail("new.target expression is not allowed here");
    lex.next();
    return mk(allowed.arguments ? AstKind::NewTarget : AstKind::Undef);  // undefined in a field or static block
  }
  if (lex.kind == T_IMPORT && lex.peekPast() == '(')
    fail("Cannot use new with import");
  Ast* callee = parseNewCallee();
  if (lex.kind == T_QDOT)
    fail("Invalid optional chain from new expression");
  Ast* n = mk(AstKind::New, at);
  n->a = callee;
  n->startLine = (u32)start;
  n->startCol = (u32)lex.prevEnd;
  if (lex.kind == '(')
    parseArgList(n->list);
  return n;
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parsePostfix() {
  const AllowIn in(*this);
  const size_t start = lex.tokStart;
  Ast* e = (lex.kind == T_NEW) ? parseNew() : parsePrimary();
  for (size_t end, at; end = lex.prevEnd, at = lex.tokStart, true;)
    if (match(T_QDOT)) {
      if (e->kind == AstKind::Super)
        err("Invalid optional chain from super property");
      if (match('[')) {
        Ast* idx = mk(AstKind::Index, at);
        idx->flag = true;
        idx->a = e;
        idx->b = parseExpr();
        expect(']');
        e = idx;
      } else if (lex.kind == '(') {
        Ast* c = mk(AstKind::Call, callPos(e, at));
        c->op = allowed.forEval();  // for a direct eval
        c->flag = true;
        c->a = e;
        c->startLine = (u32)start;
        c->startCol = (u32)end;
        parseArgList(c->list);
        e = c;
      } else if (lex.kind == T_PRIV_ID) {
        Ast* m = mk(AstKind::Member);
        m->flag = true;
        m->flag2 = true;
        m->a = e;
        m->str = text(lex.text);
        lex.next();
        e = m;
      } else {
        Ast* m = mk(AstKind::Member);
        m->flag = true;
        m->a = e;
        m->str = memberName(eatPropName());
        e = m;
      }
    } else if (match('.')) {
      Ast* m = mk(AstKind::Member);
      m->a = e;
      if (lex.kind == T_PRIV_ID) {
        if (e->kind == AstKind::Super)
          fail("Unexpected private field");
        m->flag2 = true;
        m->str = text(lex.text);
        lex.next();
      } else {
        m->str = memberName(eatPropName());
      }
      e = m;
    } else if (match('[')) {
      Ast* idx = mk(AstKind::Index, at);
      idx->a = e;
      idx->b = parseExpr();
      expect(']');
      e = idx;
    } else if (lex.kind == '(') {
      Ast* c = mk(AstKind::Call, callPos(e, at));
      c->op = allowed.forEval();  // for a direct eval
      c->a = e;
      c->startLine = (u32)start;
      c->startCol = (u32)end;
      const size_t at = lex.tokStart;
      const bool canBeArrow = at == arrowFrom;
      const bool outer = std::exchange(cover, false);
      parseArgList(c->list, canBeArrow);
      e = c;
      if (canBeArrow && lex.kind == T_ARROW && !lex.hadNewline) {
        arrowSeen = at;
        arrows.insert(at);
        return e;
      }
      if (cover)
        fail("Invalid shorthand property initializer");
      cover = outer;
    } else if (lex.kind == T_TPL_FULL || lex.kind == T_TPL_HEAD) {
      if (!e->paren && hasOptInChain(e))
        fail("Invalid tagged template on optional chain");
      e = parseTaggedTemplate(e);
    } else if ((lex.kind == T_INC || lex.kind == T_DEC) && !lex.hadNewline) {
      checkTarget(e, true, "Invalid left-hand side expression in postfix operation");
      Ast* u = mk(AstKind::Update);
      u->op = lex.kind;
      u->flag = false;  // postfix
      u->a = e;
      lex.next();
      e = u;
    } else
      break;
  return e;
}

[[gnu::noinline, gnu::cold]] Ast* Parser::parsePrimary() {
  DepthScope ds(this);
  int k = lex.kind;
  if (k == T_NUM) {
    checkLegacy();
    Ast* n = mk(AstKind::Num);
    n->num = lex.num;
    lex.next();
    return n;
  }
  if (k == T_BIGINT) {
    Ast* n = mk(AstKind::BigInt);
    n->str = text(lex.text);
    lex.next();
    return n;
  }
  if (k == T_STR) {
    checkLegacy();
    Ast* n = mk(AstKind::Str);
    n->str = text(lex.text);
    lex.next();
    return n;
  }
  if (k == '/' || k == T_SLASHEQ) {
    lex.pos = lex.tokStart;
    lex.allowRegex = true;
    k = lex.next();
  }
  if (k == T_REGEX) {
    Ast* n = mk(AstKind::Regex);
    n->str = text(lex.text);
    if (!reread)
      if (std::string e = regexError(std::string(lex.text), std::string(lex.flagsStr)); !e.empty())
        fail(std::move(e));
    if (!lex.flagsStr.empty())
      extOf(n).str2 = text(lex.flagsStr);
    lex.next();
    return n;
  }
  if ((k == T_TPL_FULL || k == T_TPL_HEAD) && lex.badEscape)
    err("Invalid escape sequence in template");
  if (k == T_TPL_FULL) {
    Ast* n = mk(AstKind::Str);
    n->str = text(lex.text);
    lex.next();
    return n;
  }
  if (k == T_TPL_HEAD) {
    Ast* n = mk(AstKind::Template);
    AstExtra& ex = extOf(n);
    ex.strList.add(mem, text(lex.text));
    lex.next();
    for (;;) {
      n->list.add(mem, parseExpr());
      if (lex.kind != '}')
        err("expected '}' in template literal");
      int tk = lex.scanTemplateTail();
      if (lex.badEscape)
        err("Invalid escape sequence in template");
      ex.strList.add(mem, text(lex.text));
      lex.next();
      if (tk == T_TPL_TAIL)
        break;
    }
    return n;
  }
  if (k == T_TRUE || k == T_FALSE) {
    Ast* n = mk(AstKind::Bool);
    n->flag = (k == T_TRUE);
    lex.next();
    return n;
  }
  if (match(T_NULL))
    return mk(AstKind::Null);
  if (match(T_UNDEF))
    return mk(AstKind::Undef);
  if (match(T_THIS))
    return mk(AstKind::This);
  if (match(T_SUPER)) {
    if (lex.kind != '(' && lex.kind != '.' && lex.kind != '[')
      err("'super' keyword unexpected here");
    if (lex.kind == '(' ? !allowed.superCall : !allowed.superProp)
      fail("'super' keyword unexpected here");
    return mk(AstKind::Super);
  }
  if (k == T_IMPORT) {
    lex.next();
    if (match('.')) {
      if (lex.isWord("meta")) {
        if (inEval || !(lex.module || inHostModule))
          fail("Cannot use 'import.meta' outside a module");
        lex.next();
        Ast* m = mk(AstKind::Ident);
        m->str = ident("__import_meta");
        return m;
      }
      if (lex.kind == T_ID && (lex.text == "defer" || lex.text == "source")) {
        lex.next();
        expect('(');
        Ast* n = mk(AstKind::DynImport);
        n->a = parseAssign();
        if (match(',')) {
          if (lex.kind != ')')
            n->b = parseAssign();
          match(',');
        }
        expect(')');
        return n;
      }
      err("expected 'meta' after 'import.'");
    }
    expect('(');
    Ast* n = mk(AstKind::DynImport);
    n->a = parseAssign();
    if (match(',')) {
      if (lex.kind != ')')
        n->b = parseAssign();
      match(',');
    }
    expect(')');
    return n;
  }
  if (k == T_FN) {
    size_t st = lex.tokStart;
    lex.next();
    return parseFunc(false, false, st);
  }
  if (lex.isWord("async")) {
    const LexState save = lex;
    size_t st = lex.tokStart;
    lex.next();
    if (!lex.hadNewline && match(T_FN))
      return parseFunc(false, true, st);
    lex = save;
  }
  if (k == T_CLASS) {
    size_t st = lex.tokStart;
    lex.next();
    return parseClass(false, st);
  }
  if (k == T_ID || k == T_LET) {
    Ast* n = mk(AstKind::Ident);
    n->str = ident(lex.text);
    checkName(n->str);
    if (!allowed.arguments && n->str == "arguments")
      fail(kNoArguments);
    if (k == T_LET)
      lex.allowRegex = false;
    lex.next();
    return n;
  }
  if (k == '(') {
    const size_t at = lex.tokStart;
    const bool canBeArrow = at == arrowFrom;
    lex.next();
    keepBody = lex.kind == T_FN;
    arrowCalled = lex.tokStart;
    if (!canBeArrow) {
      Ast* e = parseExpr();
      expect(')');
      e->paren = true;
      return e;
    }
    const bool outer = std::exchange(cover, false);
    Ast* e = nullptr;
    if (lex.kind != ')' && lex.kind != T_DOT3)
      e = parseSeq(parseAssign(true), true);
    // Nothing, a comma at the end and ...a are for parameters only
    bool onlyArrow = !e || lex.src[lex.prevEnd - 1] == ',';
    if (match(T_DOT3)) {
      onlyArrow = true;
      parseAssign(true);
    }
    const LexState close = lex;
    expect(')');
    if (lex.kind == T_ARROW && !lex.hadNewline) {
      arrowSeen = at;
      arrows.insert(at);
      return e ? e : mk(AstKind::Undef);
    }
    if (onlyArrow) {
      lex = close;
      fail("Unexpected token ')'");
    }
    if (cover)
      fail("Invalid shorthand property initializer");
    cover = outer;
    e->paren = true;
    return e;
  }
  if (match('[')) {
    Ast* a = mk(AstKind::ArrLit);
    while (lex.kind != ']' && lex.kind != T_EOF) {
      if (lex.kind == ',') {
        a->list.add(mem, nullptr);
        lex.next();
        continue;
      }
      if (match(T_DOT3)) {
        Ast* sp = mk(AstKind::Spread);
        sp->a = parseAssign(true);
        a->list.add(mem, sp);
        if (match(',')) {
          a->flag = true;  // trailing comma after spread (disallowed in destructuring)
          continue;
        }
        break;
      } else
        a->list.add(mem, parseAssign(true));
      if (!match(','))
        break;
    }
    expect(']');
    return a;
  }
  if (match('{')) {
    Ast* o = mk(AstKind::ObjLit);
    while (lex.kind != '}' && lex.kind != T_EOF) {
      ObjProp p;
      if (match(T_DOT3)) {
        p.isSpread = true;
        p.val = parseAssign(true);
        extOf(o).props.add(mem, p);
        if (match(',')) {
          o->flag = true;  // trailing comma after spread (disallowed in destructuring)
          continue;
        }
        break;
      }
      size_t omStart = lex.tokStart;
      bool mAsync = false, mGen = false;
      if (lex.isWord("async")) {
        const LexState save = lex;
        lex.next();
        if (!lex.hadNewline && lex.kind != ':' && lex.kind != ',' && lex.kind != '}' && lex.kind != '(' && lex.kind != '=')
          mAsync = true;
        else
          lex = save;
      }
      if (match('*'))
        mGen = true;
      if (!mAsync && !mGen && (lex.isWord("get") || lex.isWord("set"))) {
        const LexState save = lex;
        u8 ak = lex.text == "get" ? 1 : 2;
        lex.next();
        if (lex.kind != ':' && lex.kind != ',' && lex.kind != '}' && lex.kind != '(' && lex.kind != '=') {
          p.accKind = ak;
          if (match('[')) {
            p.keyExpr = parseAssign();
            expect(']');
          } else {
            p.key = eatPropName();
          }
          Ast* fn = mk(AstKind::Func);
          fn->flag2 = true;
          fn->str = text((ak == 1 ? "get " : "set ") + (p.keyExpr ? std::string("<accessor>") : p.key.s()));
          p.key = memberName(p.key);
          if (p.keyExpr)
            extOf(fn).nameOff = (u32)fn->str.size();
          bool prevA = inAsync, prevG = inGen;
          inAsync = false;
          inGen = false;
          const Allowed prev = std::exchange(allowed, {true, true, true, false, true, true});
          fnDepth++;
          if (ak == 1) {
            expect('(');
            expect(')');
          } else {
            expect('(');
            if (lex.kind == ')' || lex.kind == T_DOT3)
              err("Setter must have exactly one formal parameter");
            Param sp;
            if (lex.kind == '[' || lex.kind == '{')
              sp.pat = parsePattern();
            else {
              sp.name = ident(lex.text);
              checkBinding(sp.name);
              expect(T_ID);
            }
            if (match('=')) {
              sp.def = parseAssign();
              nameAnon(sp.def, sp.name);
            }
            extOf(fn).params.add(mem, sp);
            expect(')');
          }
          parseBodyOf(fn, false, false);
          setFuncSource(fn, omStart, lex.prevEnd);
          fnDepth--;
          allowed = prev;
          inAsync = prevA;
          inGen = prevG;
          p.val = fn;
          extOf(o).props.add(mem, p);
          if (!match(','))
            break;
          continue;
        }
        lex = save;
      }
      if (match('[')) {
        p.keyExpr = parseAssign();
        expect(']');
        if (lex.kind == '(') {
          p.isMethod = true;
          Ast* fn = mk(AstKind::Func);
          fn->flag2 = true;
          fn->isAsync = mAsync;
          fn->isGen = mGen;
          fn->str = text("<method>");
          extOf(fn).nameOff = (u32)fn->str.size();
          bool prevA = inAsync, prevG = inGen;
          inAsync = mAsync;
          inGen = mGen;
          const Allowed prev = std::exchange(allowed, {true, true, true, false, true, true});
          fnDepth++;
          extOf(fn).params = parseParamList();
          parseBodyOf(fn);
          setFuncSource(fn, omStart, lex.prevEnd);
          fnDepth--;
          allowed = prev;
          inAsync = prevA;
          inGen = prevG;
          p.val = fn;
        } else {
          if (mAsync || mGen)
            err("unexpected token");
          expect(':');
          p.val = parseAssign(true);
        }
      } else {
        const int kind = lex.kind;
        p.key = eatPropName();
        if (lex.kind == '(') {
          p.isMethod = true;
          Ast* fn = mk(AstKind::Func);
          fn->flag2 = true;
          fn->isAsync = mAsync;
          fn->isGen = mGen;
          fn->str = p.key;
          bool prevA = inAsync, prevG = inGen;
          inAsync = mAsync;
          inGen = mGen;
          const Allowed prev = std::exchange(allowed, {true, true, true, false, true, true});
          fnDepth++;
          extOf(fn).params = parseParamList();
          parseBodyOf(fn);
          setFuncSource(fn, omStart, lex.prevEnd);
          fnDepth--;
          allowed = prev;
          inAsync = prevA;
          inGen = prevG;
          p.val = fn;
        } else if (mAsync || mGen) {
          err("unexpected token");
        } else if (match(':')) {
          p.val = parseAssign(true);
          if (p.key != "__proto__")
            nameAnon(p.val, p.key);
        } else if (match('=')) {
          keyIsName(kind, p.key);
          Ast* ap = mk(AstKind::AssignPat);
          Ast* id = mk(AstKind::Ident);
          id->str = ident(p.key);
          ap->a = id;
          ap->b = parseAssign();
          nameAnon(ap->b, p.key);
          checkName(p.key);
          p.val = ap;
          cover = true;
        } else {
          keyIsName(kind, p.key);
          checkName(p.key);
          if (!allowed.arguments && p.key == "arguments")
            fail(kNoArguments);
          p.isShorthand = true;
          Ast* id = mk(AstKind::Ident);
          id->str = ident(p.key);
          p.val = id;
        }
        p.key = memberName(p.key);
      }
      extOf(o).props.add(mem, p);
      if (!match(','))
        break;
    }
    expect('}');
    return o;
  }
  err("unexpected expression");
}

// --- Bytecode Compiler (AST -> JSProto with Lexical Closures, Classes & Loop Hints) ---

// A copy of a function and those in it, as it was compiled. It is of `set`, and of it has the private names where the
// original has those of the text
JSProto* copyProto(JSRuntime* rt, const JSProto* s, const std::shared_ptr<PrivSet>& set) {
  rt->protos.push_back(std::make_unique<JSProto>());
  JSProto* const p = rt->protos.back().get();
#define SAME(x) p->x = s->x
  SAME(name), SAME(nameOff), SAME(sourceBuf), SAME(sourceOff), SAME(sourceLen), SAME(isHostScript), SAME(fileName), SAME(scope), SAME(callScope), SAME(referrer);
  SAME(startLine), SAME(startCol), SAME(length), SAME(nparams), SAME(nlocals), SAME(isArrow), SAME(isMethod), SAME(isCtor), SAME(isDerivedCtor), SAME(isDefaultDerivedCtor);
  SAME(hasRest), SAME(hasArguments), SAME(hasNonSimpleParams), SAME(usesNewTarget), SAME(usesUserNewTarget), SAME(isStrict), SAME(hasTry), SAME(hasLoops), SAME(hasHoClosure);
  SAME(isAsync), SAME(isGen), SAME(bindsAtCall), SAME(neverWaits), SAME(isIife), SAME(elideArgsLocal), SAME(forwardCtorSelfUv), SAME(derivedThisLocal), SAME(forwardCtorStatic), SAME(constUpvalMask), SAME(iifeConstUpvalMask);
  SAME(mappedArgSlots), SAME(code), SAME(nums), SAME(vals), SAME(objLits), SAME(regexLits), SAME(upvalDescs), SAME(places), SAME(callees), SAME(loops), SAME(splits), SAME(switches), SAME(evalSites);
  SAME(hasUnpinnedVals), SAME(privBase), SAME(privCount), SAME(isClassEval);
#undef SAME
  p->id = (u32)rt->protos.size() - 1;
  p->privSet = set;
  p->classEvalRan = true;  // the names of the text are taken
  p->forwardCtorPropId = set->named(s->forwardCtorPropId);
  if (s->calleeBuf)
    p->calleeBuf = std::make_unique<std::string>(*s->calleeBuf);
  p->isLazy = s->isLazy;  // then it uses no private names of the class
  if (s->lazy)
    p->lazy = std::make_unique<LazyFuncInfo>(*s->lazy);
  for (BcInst& in : p->code)
    if (in.op == BcOp::HasPriv)
      in.imm = set->named(in.imm);
  for (std::vector<u32>& keys : p->objLits)
    for (u32& pid : keys)
      pid = set->named(pid);
  for (EvalSite& site : p->evalSites)
    for (auto& [name, n] : site.privPids)
      for (u32* pid : {&n.pid, &n.setter, &n.brand})
        *pid = set->named(*pid);
  p->elemICs.resize(s->elemICs.size());
  p->propICs.resize(s->propICs.size());
  for (size_t i = 0; i < p->propICs.size(); i++) {
    PropIC& ic = p->propICs[i];
    ic.propId = set->named(s->propICs[i].propId);
    ic.priv = s->propICs[i].priv;
    ic.owner = s->propICs[i].owner ? p : nullptr;
  }
  p->callICs.resize(s->callICs.size());
  for (size_t i = 0; i < p->callICs.size(); i++)
    p->callICs[i].owner = s->callICs[i].owner ? p : nullptr;
  const size_t bytes = sizeof(JSProto) + p->code.size() * sizeof(BcInst) + p->propICs.size() * sizeof(PropIC) + p->callICs.size() * sizeof(CallIC);
  rt->codeMade += bytes;
  tableGrowth += bytes;
  oldTextGrowth += bytes;
  if (p->hasUnpinnedVals)
    rt->noteRootProto(p);
  p->subProtos.reserve(s->subProtos.size());
  for (const JSProto* sub : s->subProtos)
    p->subProtos.push_back(copyProto(rt, sub, set));
  return p;
}

// ECMA-262 15.7.14: every evaluation of a class has private names of its own. The function that it is in gets a copy with
// others, unless it is the first one
JSVal natEvalClass(JSRuntime* rt, JSVal, const JSVal* a, u32) {
  rt->checkStack();
  JSVal roots[2] = {a[0], JS_UNDEF};
  GcFrame gf{rt->gcTop, roots, 2};
  rt->gcTop = &gf;
  JSProto* const text = asPtr<JSClosure>(a[0])->proto;
  if (std::exchange(text->classEvalRan, true)) {
    u32 base;
    if (auto& bases = rt->freePrivSets[text->privBase]; !bases.empty()) {
      base = bases.back();
      bases.pop_back();
    } else {
      base = (u32)rt->propNames.size();
      for (u32 i = 0; i < text->privCount; i++)
        rt->newPrivateId(std::string(rt->propNames[text->privBase + i]), (JSRuntime::PrivKind)rt->propSymId[text->privBase + i]);
    }
    JSProto* const own = copyProto(rt, text, std::make_shared<PrivSet>(rt->unusedPrivSets, text->privBase, base, text->privCount, text->privSet));
    own->held = true;
    const JSClosure* from = asPtr<JSClosure>(roots[0]);
    JSClosure* const cl = rt->newClosure(own, nullptr, from->nupvals);
    from = asPtr<JSClosure>(roots[0]);
    own->held = false;
    roots[1] = fromPtr(TAG_FUNC, cl);
    std::copy_n(from->upvals, from->nupvals, cl->upvals);
    cl->superCtor = from->superCtor;
    cl->superProto = from->superProto;
    cl->homeObj = from->homeObj;
    cl->realm = from->realm;
    rt->noteClosureUpvals(own, cl);
    roots[0] = roots[1];
  }
  const JSVal made = rt->call(roots[0], JS_UNDEF, nullptr, 0);
  rt->gcTop = gf.prev;
  return made;
}

u32 Compiler::emit(BcOp op, u32 imm, u32 aux) {
  if (op == BcOp::BinOp && imm == B_INSTANCEOF && fc->proto->isHostScript)
    imm = B_KINDOF;  // objects of other windows, too
  if (!fc->loops.empty() && op == BcOp::StoreCell && imm < fc->localReassigned.size())
    fc->localReassigned[imm] = true;
  if (fc->proto->isIife && (op == BcOp::MakeArguments || op == BcOp::ArgsLen || op == BcOp::ArgsElem)) {
    auto clearIifeTree = [&](auto& self, JSProto* pr) -> void {
      if (!pr)
        return;
      rt.checkStack();
      pr->isIife = false;
      for (const BcInst& bi : pr->code)
        if (bi.op == BcOp::SetProp && bi.imm < pr->propICs.size())
          rt.markPropMutInFn(pr->propICs[bi.imm].propId);
        else if (bi.op == BcOp::DelProp || bi.op == BcOp::DefAccessor)
          rt.markPropMutInFn(bi.imm);
      for (JSProto* sp : pr->subProtos)
        if (sp && sp->isIife)
          self(self, sp);
    };
    clearIifeTree(clearIifeTree, fc->proto);
  }
  if (!fc->isGlobal || !fc->loops.empty()) {
    if (op == BcOp::StoreGlobal && imm < rt.globalMutInFn.size()) {
      if (!fc->loops.empty())
        rt.globalMutInFn[imm] = 255;
      else if (rt.globalMutInFn[imm] < 255)
        rt.globalMutInFn[imm]++;
    }
  }
  if (!(fc->isGlobal || fc->proto->isIife) || !fc->loops.empty()) {
    if (op == BcOp::SetProp && imm < fc->proto->propICs.size())
      rt.markPropMutInFn(fc->proto->propICs[imm].propId);
    else if (op == BcOp::DelProp || op == BcOp::DefAccessor)
      rt.markPropMutInFn(imm);
  }
  if (fc->pos != fc->posNoted && mayThrow(op))
    notePlace();
  fc->proto->code.push_back(BcInst{op, imm, aux});
  return curPc() - 1;
}

bool Compiler::mayThrow(BcOp op) {
  switch (op) {
  case BcOp::PushNum:
  case BcOp::PushVal:
  case BcOp::PushThis:
  case BcOp::Pop:
  case BcOp::Dup:
  case BcOp::Dup2:
  case BcOp::Swap:
  case BcOp::LoadLocal:
  case BcOp::StoreLocal:
  case BcOp::AllocUpval:
  case BcOp::LoadCell:
  case BcOp::StoreCell:
  case BcOp::LoadUpval:
  case BcOp::StoreUpval:
  case BcOp::Jmp:
  case BcOp::JmpFalse:
  case BcOp::JmpTrue:
  case BcOp::JmpNotNullish:
  case BcOp::Switch:
  case BcOp::PushTry:
  case BcOp::PopTry:
  case BcOp::GetThrown:
  case BcOp::NewObj:
  case BcOp::NewArr:
  case BcOp::Closure:
  case BcOp::MakeArguments:
  case BcOp::ArgsLen:
  case BcOp::GetNewTarget:
  case BcOp::CollectRest:
  case BcOp::Ret: return false;
  default: return true;
  }
}

// Takes the object and the value from the stack, and leaves the value
void Compiler::emitSetMember(const MemberRef& r) {
  if (r.ic != ~0u) {
    emit(BcOp::SetProp, r.ic);
    return;
  }
  const u32 val = allocLocal();
  emit(BcOp::StoreLocal, val);
  emit(BcOp::Pop);
  emit(BcOp::Dup);
  emit(BcOp::GetProp, addPropIC(r.priv.brand, PRIV_ACCESS));
  emit(BcOp::GetProp, addPropIC(r.priv.setter, PRIV_ACCESS));
  emit(BcOp::LoadLocal, val);
  emit(BcOp::CallMethod, addCallIC(), 1);
  emit(BcOp::Pop);
  emit(BcOp::LoadLocal, val);
}

u32 Compiler::addCallIC(const Ast* call) {
  JSProto* p = fc->proto;
  u32 idx = (u32)p->callICs.size();
  CallIC ic;
  ic.owner = p;
  p->callICs.push_back(ic);
  if (call && call->startLine < call->startCol) {
    p->callees.resize(idx + 1);
    if (p->sourceBuf) {
      p->callees[idx] = {call->startLine, call->startCol};
    } else {
      if (!p->calleeBuf)
        p->calleeBuf = std::make_unique<std::string>();
      u32 off = (u32)p->calleeBuf->size();
      appendCalleeText(call->a, *p->calleeBuf);
      p->callees[idx] = {off, (u32)p->calleeBuf->size()};
    }
  }
  return idx;
}

// What a for-in or for-of goes over: the names that the loop declares have no value there
void Compiler::compileLoopHead(const Ast* s) {
  OnFrame<std::unordered_set<std::string_view>> own(&rt), inner(&rt);
  const u8 flags = precomputeAstFlags(s->a);
  if (s->op && s->op != T_VAR) {
    ownIdents(s->a, own);
    if (flags & SF_FUNC)
      collectRefs(s->a, inner, false);
  }
  fc->scopes.emplace_back();
  auto declare = [&](const std::string& nm) {
    const bool boxed = inner.count(nm) || (flags & SF_EVAL);
    if (!boxed && !own.count(nm))
      return;
    const u32 slot = allocLocal(nm, boxed, false, true, false);
    if (boxed)
      emit(BcOp::AllocUpval, slot);
    emitVal(JS_TDZ);
    emit(boxed ? BcOp::StoreCell : BcOp::StoreLocal, slot);
    emit(BcOp::Pop);
  };
  if (s->op && s->op != T_VAR) {
    if (s->c)
      forEachPatName(s->c, declare);
    else
      declare(s->str);
  }
  compileExpr(s->a);
  fc->scopes.pop_back();
}

u16 Compiler::precomputeAstFlags(Ast* n) {
  if (!n || atStackEnd())
    return 0;
  if (n->scanFlags & SF_SCANNED)
    return n->scanFlags & ~SF_SCANNED;
  u16 fl = 0;
  if (n->kind == AstKind::Call && n->a && n->a->kind == AstKind::Ident && n->a->str == "eval")
    fl |= SF_EVAL | SF_OWN_EVAL;
  if (n->kind == AstKind::Ident && n->str == "arguments")
    fl |= SF_ARGS;
  if (n->kind == AstKind::NewTarget)
    fl |= SF_NT | SF_USER_NT;
  else if (n->kind == AstKind::Call && n->a && n->a->kind == AstKind::Super)
    fl |= SF_NT;
  if (n->kind == AstKind::Super)
    fl |= SF_SUPER;
  if (isAwaitNode(n))
    fl |= SF_AWAIT;
  auto merge = [&](Ast* ch, bool stopLex, u16 pass = SF_EVAL | SF_FUNC | SF_AWAIT | SF_OWN_EVAL) {
    if (!ch)
      return;
    u16 cf = precomputeAstFlags(ch);
    fl |= (cf & pass);
    if (ch->kind != AstKind::Func || ch->flag)
      fl |= cf & SF_SUPER;
    if (!stopLex)
      fl |= (cf & (SF_ARGS | SF_NT | SF_USER_NT));
  };
  if (n->kind == AstKind::Func) {
    fl |= SF_FUNC;
    bool stopLex = !n->flag;
    for (const auto& par : n->params()) {
      merge(par.pat, stopLex);
      merge(par.def, stopLex);
    }
    merge(n->a, stopLex);
    if (const LazyBody* b = n->lazy(); b && !n->a && !stopLex)
      for (LazyBody::FreeName f : b->freeNames) {
        const std::string& nm = b->names->names[f.id].text;
        if (nm == "arguments")
          fl |= SF_ARGS;
        else if (nm == "<new.target>")
          fl |= SF_NT | SF_USER_NT;
      }
    fl &= ~(SF_AWAIT | SF_OWN_EVAL);
  } else if (n->kind == AstKind::Class) {
    fl |= SF_FUNC;
    merge(n->a, false);
    for (const auto& m : n->methods()) {
      merge(m.keyExpr, false);
      const u16 outer = fl;
      merge(m.fn, m.elemKind != 1, SF_EVAL | SF_FUNC);
      fl &= outer | ~SF_SUPER;
    }
  } else {
    merge(n->a, false);
    merge(n->b, false);
    merge(n->c, false);
    merge(n->d, false);
    for (Ast* ch : n->list)
      merge(ch, false);
    for (const auto& p : n->props()) {
      merge(p.keyExpr, false);
      merge(p.val, false);
    }
    for (const auto& v : n->vars()) {
      merge(v.pat, false);
      merge(v.init, false);
    }
    for (const auto& par : n->params()) {
      merge(par.pat, false);
      merge(par.def, false);
    }
    for (const auto& m : n->methods()) {
      merge(m.keyExpr, false);
      merge(m.fn, false);
    }
  }
  n->scanFlags = fl | SF_SCANNED;
  return fl;
}

// Notes what each function of a tree uses, as collectRefs() tells it, in one walk over all of it
void Compiler::noteUses(const Ast* n, NameUses& uses, u32 fn, NameTable& texts) {
  if (!n || atStackEnd())
    return;
  switch (n->kind) {
  case AstKind::Ident: uses.add(*n->str.n, fn); break;
  case AstKind::This:
  case AstKind::Super: uses.add(AstStr::kThis, fn); break;
  case AstKind::NewTarget: uses.add(AstStr::kNewTarget, fn); break;
  case AstKind::Call:
    if (n->a && n->a->kind == AstKind::Super)
      uses.add(AstStr::kNewTarget, fn);
    break;
  case AstKind::Func: {
    if (!n->str.empty())
      uses.add(*n->str.n, fn);
    const u32 own = ++uses.nfns;
    for (const auto& p : n->params()) {
      noteUses(p.pat, uses, own, texts);
      noteUses(p.def, uses, own, texts);
    }
    if (const LazyBody* b = n->lazy())
      for (LazyBody::FreeName f : b->freeNames)
        uses.add(b->names->names[f.id], own);
    noteUses(n->a, uses, own, texts);
    if (n->ext) {
      n->ext->uses = &uses;
      n->ext->fnFirst = own;
      n->ext->fnLast = uses.nfns;
    }
    return;
  }
  case AstKind::Class:
    if (evaluatedOften(n))
      fn = ++uses.nfns;  // by a function of its own
    noteUses(n->a, uses, fn, texts);
    for (const auto& m : n->methods()) {
      noteUses(m.keyExpr, uses, fn, texts);
      if (m.fn)
        noteUses(m.fn, uses, ++uses.nfns, texts);
    }
    return;
  case AstKind::Export:
    if (n->str.empty()) {
      const u32 other = ++uses.nfns;
      auto add = [&](const AstStr& nm) { uses.add(*nm.n, other); };
      if (!n->imports().empty()) {
        for (const auto& sp : n->imports())
          add({texts.add(sp.local)});
      } else if (n->a && n->a->kind == AstKind::VarDecl) {
        for (const auto& vi : n->a->vars())
          if (vi.pat)
            forEachPatName(vi.pat, add);
          else if (!vi.name.empty())
            add(vi.name);
      } else if (n->a && (n->a->kind == AstKind::Func || n->a->kind == AstKind::Class) && !n->a->str.empty()) {
        add(n->a->str);
      }
    }
    break;
  default: break;
  }
  for (const Ast* ch : {n->a, n->b, n->c, n->d})
    noteUses(ch, uses, fn, texts);
  for (const Ast* ch : n->list)
    noteUses(ch, uses, fn, texts);
  for (const auto& p : n->props()) {
    noteUses(p.keyExpr, uses, fn, texts);
    noteUses(p.val, uses, fn, texts);
  }
  for (const auto& v : n->vars()) {
    noteUses(v.pat, uses, fn, texts);
    noteUses(v.init, uses, fn, texts);
  }
}

// A function that the compiler made itself has no numbers
void Compiler::useNumbers(const Ast* root, FnCtx& ctx) {
  if (const AstExtra* ex = root->ext; ex && ex->uses) {
    ctx.uses = ex->uses;
    ctx.usesFrom = ex->fnFirst + 1;
    ctx.usesTo = ex->fnLast;
    return;
  }
  for (const auto& par : root->params()) {
    collectRefs(par.pat, ctx.capturedNames, false);
    collectRefs(par.def, ctx.capturedNames, false);
  }
  collectRefs(root->kind == AstKind::Func ? root->a : root, ctx.capturedNames, false);
}

bool Compiler::declaresLexical(const LexScope& sc, const std::string& name) {
  bool found = false;
  auto pattern = [&](const Ast* pat) { forEachPatName(pat, [&](const std::string& nm) { found |= nm == name; }); };
  auto decl = [&](const Ast* s) {
    if (!s)
      return;
    if (s->kind == AstKind::Class || (s->kind == AstKind::Func && sc.up)) {
      found |= s->str == name;
    } else if (s->kind == AstKind::VarDecl && s->op != T_VAR) {
      for (const auto& v : s->vars())
        if (v.pat)
          pattern(v.pat);
        else
          found |= v.name == name;
    }
  };
  const Ast* n = sc.node;
  if (n->kind == AstKind::Block) {
    for (const Ast* s : n->list)
      decl(s);
  } else if (n->kind == AstKind::Switch) {
    for (const Ast* cs : n->list)
      for (const Ast* s : cs->list)
        decl(s);
  } else if (n->kind == AstKind::For) {
    decl(n->a);
  } else if (n->kind == AstKind::Try) {
    if (n->d)
      pattern(n->d);
  } else if (n->op && n->op != T_VAR) {  // for-in and for-of
    if (n->c)
      pattern(n->c);
    else
      found = n->str == name;
  }
  return found;
}

// The objects of `with` that a name is looked up in before its own binding
auto Compiler::collectWithChain(const std::string& identName) -> WithRef {
  WithRef out;
  if (!hasAnyWith())
    return out;
  auto add = [&](FnCtx* cur, const std::string& name, u32 slot) {
    if (cur == fc && slot != UINT32_MAX) {
      out.objs.push_back(VarRef{VarKind::Cell, slot});
    } else {
      int uv = resolveUpvalIn(fc, name);
      if (uv < 0)
        return;
      out.objs.push_back(VarRef{VarKind::Upval, (u32)uv});
    }
    out.objs.back().evalVars = name.rfind(kEvalVars, 0) == 0;
    out.names.push_back(name);
  };
  for (FnCtx* cur = fc; cur; cur = cur->parent) {
    int matchScope = -1;
    for (int i = (int)cur->scopes.size() - 1; i >= 0; i--) {
      if (cur->scopes[(size_t)i].find(identName) != cur->scopes[(size_t)i].end()) {
        matchScope = i;
        break;
      }
    }
    for (int wi = (int)cur->withSlots.size() - 1; wi >= 0; wi--) {
      const auto& wb = cur->withSlots[(size_t)wi];
      if (matchScope >= (int)wb.scopeDepth)
        break;
      add(cur, wb.name, wb.slot);
    }
    if (matchScope >= 0)
      break;
    if (cur->evalSite) {
      size_t n = cur->evalSite->withs.size();
      for (const EvalBinding& b : cur->evalSite->bindings)
        if (b.name == identName)
          n = b.withs;
      const EvalVars* ev = cur->evalVars;
      for (size_t i = 0; i < n; i++) {
        const bool vars = ev && cur->evalSite->withs[i] == ev->object;
        if (vars && ev->names.count(identName))
          break;
        if (!vars || !ev->skip || identName.empty())
          add(cur, cur->evalSite->withs[i], UINT32_MAX);
      }
      break;
    }
  }
  return out;
}

// Assigns the value on the stack, which stays there, and gives the local of the base back
void Compiler::emitAssignRef(const VarRef& r, u32 base) {
  if (base == UINT32_MAX)
    return emitAssignVar(r);
  const u32 val = takeWithTemp();
  emit(BcOp::StoreLocal, val);
  emit(BcOp::Pop);
  emit(BcOp::LoadLocal, base);
  const u32 jMiss = emit(BcOp::JmpFalse);
  emit(BcOp::LoadLocal, base);
  emit(BcOp::LoadLocal, val);
  emit(BcOp::SetProp, addPropIC(r.idx));
  const u32 jEnd = emit(BcOp::Jmp);
  patch(jMiss, curPc());
  emit(BcOp::LoadLocal, val);
  emitAssignVar(r.with->inner);
  patch(jEnd, curPc());
  fc->withTempsUsed -= 2;
}

// Function to call and the `this` for it
void Compiler::emitLoadCallee(const VarRef& r) {
  if (r.kind == VarKind::With) {
    emitWithLookup(
        r,
        [&](const VarRef& obj) {
          if (obj.evalVars)
            emitVal(JS_UNDEF);
          emitLoadVar(obj);
          if (!obj.evalVars)
            emit(BcOp::Dup);
          emit(BcOp::GetProp, addPropIC(r.idx));
        },
        [&] { emitLoadCallee(r.with->inner); });
  } else {
    emitVal(JS_UNDEF);
    emitLoadVar(r);
  }
}

int Compiler::resolveUpvalIn(FnCtx* ctx, const std::string& name) {
  if (auto it = ctx->upvalMap.find(name); it != ctx->upvalMap.end())
    return (int)it->second;
  if (!ctx->parent)
    return -1;
  int pLoc = findLocalIn(ctx->parent, name);
  if (pLoc >= 0) {
    u32 idx = (u32)ctx->proto->upvalDescs.size();
    ctx->proto->upvalDescs.push_back(UpvalDesc{true, (u32)pLoc});
    ctx->upvalMap[name] = idx;
    ctx->upvalIsConst.push_back(ctx->parent->localIsConst[(size_t)pLoc]);
    if (idx < 64 && neverChanges(ctx->upvalIsConst.back()))
      ctx->proto->constUpvalMask |= (1ULL << idx);
    ctx->upvalMayTdz.push_back(ctx->parent->localIsLexical[(size_t)pLoc] && !ctx->parent->localInitDone[(size_t)pLoc]);
    return (int)idx;
  }
  if (ctx->parent->isGlobal)
    return -1;
  rt.checkStack();
  int pUv = resolveUpvalIn(ctx->parent, name);
  if (pUv >= 0) {
    u32 idx = (u32)ctx->proto->upvalDescs.size();
    ctx->proto->upvalDescs.push_back(UpvalDesc{false, (u32)pUv});
    ctx->upvalMap[name] = idx;
    ctx->upvalIsConst.push_back((size_t)pUv < ctx->parent->upvalIsConst.size() ? ctx->parent->upvalIsConst[(size_t)pUv] : (u8)0u);
    if (idx < 64 && neverChanges(ctx->upvalIsConst.back()))
      ctx->proto->constUpvalMask |= (1ULL << idx);
    ctx->upvalMayTdz.push_back((size_t)pUv < ctx->parent->upvalMayTdz.size() && ctx->parent->upvalMayTdz[(size_t)pUv]);
    return (int)idx;
  }
  return -1;
}

void Compiler::emitLoadVar(const VarRef& r, bool forTypeof) {
  if (r.kind == VarKind::With) {
    emitWithLookup(
        r,
        [&](const VarRef& obj) {
          emitLoadVar(obj);
          emit(BcOp::GetProp, addPropIC(r.idx));
        },
        [&] { emitLoadVar(r.with->inner, forTypeof); });
  } else if (r.kind == VarKind::Import) {
    emitLoadLiveImport(*r.import);
  } else if (r.kind == VarKind::Local) {
    emit(BcOp::LoadLocal, r.idx);
    if (r.idx < fc->localInitDone.size() && !fc->localInitDone[r.idx])
      emit(BcOp::CheckTdz, r.tdzName);
  } else if (r.kind == VarKind::Cell) {
    emit(BcOp::LoadCell, r.idx);
    if (r.idx < fc->localInitDone.size() && !fc->localInitDone[r.idx])
      emit(BcOp::CheckTdz, r.tdzName);
  } else if (r.kind == VarKind::Upval) {
    emit(BcOp::LoadUpval, r.idx);
    if (r.idx < fc->upvalMayTdz.size() && fc->upvalMayTdz[r.idx])
      emit(BcOp::CheckTdz, r.tdzName);
  } else if (forTypeof) {
    emit(BcOp::LoadGlobal, r.idx, 1u);
  } else {
    emit(BcOp::LoadGlobal, r.idx);
  }
}

void Compiler::emitStoreVar(const VarRef& r) {
  if (r.kind == VarKind::Local)
    emit(BcOp::StoreLocal, r.idx);
  else if (r.kind == VarKind::Cell) {
    if (r.idx < fc->localReassigned.size())
      fc->localReassigned[r.idx] = true;
    emit(BcOp::StoreCell, r.idx);
  } else if (r.kind == VarKind::Upval) {
    FnCtx* c = fc;
    u32 uid = r.idx;
    while (c && c->parent && uid < c->proto->upvalDescs.size()) {
      UpvalDesc d = c->proto->upvalDescs[uid];
      if (d.inLocal) {
        if (d.idx < c->parent->localReassigned.size())
          c->parent->localReassigned[d.idx] = true;
        break;
      }
      c = c->parent;
      uid = d.idx;
    }
    emit(BcOp::StoreUpval, r.idx);
  } else {
    if (r.idx < rt.globalConst.size())
      rt.markGlobalConstMut(r.idx);
    emit(BcOp::StoreGlobal, r.idx);
  }
}

void Compiler::emitAssignVar(const VarRef& r) {
  if (r.kind == VarKind::With) {
    const u32 val = takeWithTemp();
    emit(BcOp::StoreLocal, val);
    emit(BcOp::Pop);
    emitWithLookup(
        r,
        [&](const VarRef& obj) {
          emitLoadVar(obj);
          emit(BcOp::LoadLocal, val);
          emit(BcOp::SetProp, addPropIC(r.idx));
        },
        [&] {
          emit(BcOp::LoadLocal, val);
          emitAssignVar(r.with->inner);
        });
    fc->withTempsUsed--;
    return;
  }
  if (r.kind == VarKind::Import) {
    emit(BcOp::ThrowConst);
    return;
  }
  if (r.kind == VarKind::Local || r.kind == VarKind::Cell) {
    if (r.idx < fc->localInitDone.size() && !fc->localInitDone[r.idx]) {
      emit(r.kind == VarKind::Cell ? BcOp::LoadCell : BcOp::LoadLocal, r.idx);
      emit(BcOp::CheckTdz, r.tdzName);
      emit(BcOp::Pop);
    }
    if (r.idx < fc->localIsConst.size() && fc->localIsConst[r.idx]) {
      if (fc->localIsConst[r.idx] == 2u && !fc->proto->isStrict)
        return;
      emit(BcOp::ThrowConst);
    }
    if (r.kind == VarKind::Cell && r.idx < fc->localReassigned.size())
      fc->localReassigned[r.idx] = true;
  } else if (r.kind == VarKind::Upval) {
    if (r.idx < fc->upvalMayTdz.size() && fc->upvalMayTdz[r.idx]) {
      emit(BcOp::LoadUpval, r.idx);
      emit(BcOp::CheckTdz, r.tdzName);
      emit(BcOp::Pop);
    }
    if (r.idx < fc->upvalIsConst.size() && fc->upvalIsConst[r.idx]) {
      if (fc->upvalIsConst[r.idx] == 2u && !fc->proto->isStrict)
        return;
      emit(BcOp::ThrowConst);
    }
    FnCtx* c = fc;
    u32 uid = r.idx;
    while (c && c->parent && uid < c->proto->upvalDescs.size()) {
      UpvalDesc d = c->proto->upvalDescs[uid];
      if (d.inLocal) {
        if (d.idx < c->parent->localReassigned.size())
          c->parent->localReassigned[d.idx] = true;
        break;
      }
      c = c->parent;
      uid = d.idx;
    }
  } else if (r.kind == VarKind::Global) {
    const auto own = newLexicals.find(r.idx);
    if (own != newLexicals.end() ? own->second : rt.globalIsConst[r.idx]) {
      const bool readOnly = own == newLexicals.end() && !rt.globalLexical[r.idx];  // undefined, NaN, Infinity
      if (readOnly && !fc->proto->isStrict)
        return;
      if (!readOnly) {
        emit(BcOp::LoadGlobal, r.idx);  // throws if it is too early
        emit(BcOp::Pop);
      }
      emit(BcOp::ThrowConst, readOnly ? 0x20000000u + r.idx : 0u);
    }
    if (r.idx < rt.globalConst.size())
      rt.markGlobalConstMut(r.idx);
    emit(BcOp::StoreGlobal, r.idx, fc->proto->isStrict ? 1u : 0u);
    return;
  }
  emitStoreVar(r);
}

[[gnu::noinline, gnu::cold]] void Compiler::forEachPatNameRaw(const Ast* pat, void (*cb)(void*, const AstStr&), void* ud) {
  if (!pat || atStackEnd())
    return;
  if (pat->kind == AstKind::Ident) {
    if (!pat->str.empty())
      cb(ud, pat->str);
    return;
  }
  if (pat->kind == AstKind::AssignPat || pat->kind == AstKind::Assign || pat->kind == AstKind::Spread ||
      pat->kind == AstKind::RestPat) {
    forEachPatNameRaw(pat->a, cb, ud);
    return;
  }
  if (pat->kind == AstKind::ArrPat || pat->kind == AstKind::ArrLit) {
    for (const Ast* el : pat->list)
      forEachPatNameRaw(el, cb, ud);
    return;
  }
  if (pat->kind == AstKind::ObjPat || pat->kind == AstKind::ObjLit)
    for (const auto& p : pat->props())
      forEachPatNameRaw(p.val, cb, ud);
}

// Identifiers that n uses when it runs, so without those in functions
void Compiler::ownIdents(const Ast* n, std::unordered_set<std::string_view>& out) {
  if (!n || atStackEnd() || n->kind == AstKind::Func)
    return;
  if (n->kind == AstKind::Ident)
    out.insert(n->str);
  for (const Ast* ch : {n->a, n->b, n->c, n->d})
    ownIdents(ch, out);
  for (const Ast* ch : n->list)
    ownIdents(ch, out);
  for (const auto& p : n->props()) {
    ownIdents(p.keyExpr, out);
    ownIdents(p.val, out);
  }
  for (const auto& v : n->vars()) {
    ownIdents(v.init, out);
    patIdents(v.pat, out);
  }
  for (const auto& m : n->methods()) {
    ownIdents(m.keyExpr, out);
    if (m.elemKind == 1)
      ownIdents(m.fn, out);
  }
}

// The same of a pattern in a declaration: its keys and defaults, not the names it declares
void Compiler::patIdents(const Ast* pat, std::unordered_set<std::string_view>& out) {
  if (!pat || atStackEnd() || pat->kind == AstKind::Ident)
    return;
  if (pat->kind == AstKind::AssignPat || pat->kind == AstKind::Assign)
    ownIdents(pat->b, out);
  patIdents(pat->a, out);
  for (const Ast* el : pat->list)
    patIdents(el, out);
  for (const auto& p : pat->props()) {
    ownIdents(p.keyExpr, out);
    patIdents(p.val, out);
  }
}

// Whether super() has run after n, and nothing used `this` before
auto Compiler::superAt(const Ast* n) -> SuperAt {
  if (!n || !mayUseThis(n))
    return SuperAt::None;
  auto first = [](std::initializer_list<const Ast*> parts) {
    for (const Ast* p : parts)
      if (const SuperAt at = superAt(p); at != SuperAt::None)
        return at;
    return SuperAt::None;
  };
  if (isSuperCall(n))
    return std::any_of(n->list.begin(), n->list.end(), mayUseThis) ? SuperAt::Unclear : SuperAt::Done;
  if (n->kind == AstKind::ExprStmt)
    return superAt(n->a);
  if (n->kind == AstKind::Assign && n->op == '=' && n->a->kind == AstKind::Ident)
    return superAt(n->b);
  if (n->kind == AstKind::Block || n->kind == AstKind::Seq) {
    for (const Ast* st : n->list)
      if (const SuperAt at = superAt(st); at != SuperAt::None)
        return at;
  } else if (n->kind == AstKind::VarDecl) {
    for (const auto& v : n->vars())
      if (const SuperAt at = first({v.init, v.pat}); at != SuperAt::None)
        return at;
  }
  return SuperAt::Unclear;
}

// Gives the values of a local that never meet locals of their own. Scripts that were made small use a name for an
// array here and a number there, and then nothing would be known about the type of the local
void Compiler::splitLocals(JSProto* p) {
  const u32 n = (u32)p->code.size(), nl = p->nlocals;
  if (!p->evalSites.empty() || !p->mappedArgSlots.empty() || !n)
    return;
  constexpr u32 kNone = ~0u;
  std::vector<u32> stores(nl, 0), cand(nl, kNone);  // stores: kNone for what the instructions do not say
  for (u32 l = 0; l < p->nparams && l < nl; l++)
    stores[l] = 1;
  const auto keep = [&](u32 l) {
    if (l < nl)
      stores[l] = kNone;
  };
  for (const BcInst& bi : p->code)
    if (bi.op == BcOp::StoreLocal) {
      if (bi.imm < nl && stores[bi.imm] != kNone)
        stores[bi.imm]++;
    } else if (bi.op == BcOp::AllocUpval || bi.op == BcOp::LoadCell || bi.op == BcOp::StoreCell || bi.op == BcOp::MakeArguments) {
      keep(bi.imm);
    } else if (bi.op == BcOp::CollectRest) {
      keep(bi.aux);
    } else if (bi.op == BcOp::WithObj || bi.op == BcOp::WithHas) {
      return;
    } else if (bi.op == BcOp::Closure) {
      for (const UpvalDesc& d : p->subProtos[bi.imm]->upvalDescs)
        if (d.inLocal)
          keep(d.idx);
    }
  keep(p->elideArgsLocal);
  keep(p->derivedThisLocal);
  for (const ForLoopHint& h : p->loops)
    if (h.isForOf)
      for (u32 l : {h.ivLocal, h.boundLocal, h.stepLocal, h.iterLocal, h.elemLocal})
        keep(l);
  std::vector<u32> locals;
  for (u32 l = 0; l < nl; l++)
    if (stores[l] != kNone && stores[l] > 1) {
      cand[l] = (u32)locals.size();
      locals.push_back(l);
    }
  if (locals.empty())
    return;
  // Basic blocks and which of the locals are read after their start
  std::vector<u32> bbOf(n, 0), start;
  const auto lead = [&](u32 pc) {
    if (pc < n)
      bbOf[pc] = 1;
  };
  lead(0);
  for (u32 pc = 0; pc < n; pc++) {
    const BcInst& bi = p->code[pc];
    switch (bi.op) {
    case BcOp::Switch:
      for (u32 t : p->switches[bi.imm].uniqueTargets)
        lead(t);
      lead(p->switches[bi.imm].defPc);
      lead(pc + 1);
      break;
    case BcOp::Jmp:
    case BcOp::JmpFalse:
    case BcOp::JmpTrue:
    case BcOp::JmpNotNullish: lead(bi.imm); [[fallthrough]];
    case BcOp::Ret:
    case BcOp::Throw: lead(pc + 1); break;
    case BcOp::PushTry: lead(bi.imm); break;
    default: break;
    }
  }
  for (const ForLoopHint& h : p->loops)
    lead(h.headerPc);
  for (u32 pc = 0; pc < n; pc++) {
    if (bbOf[pc])
      start.push_back(pc);
    bbOf[pc] = (u32)start.size() - 1;
  }
  const u32 nB = (u32)start.size();
  start.push_back(n);
  const auto eachNext = [&](u32 b, auto&& fn) {
    const u32 last = start[b + 1] - 1;
    const BcInst& bi = p->code[last];
    if (bi.op == BcOp::Switch) {
      for (u32 t : p->switches[bi.imm].uniqueTargets)
        fn(bbOf[t]);
      fn(bbOf[p->switches[bi.imm].defPc]);
      return;
    }
    if (bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish)
      if (bi.imm < n)
        fn(bbOf[bi.imm]);
    if (bi.op != BcOp::Jmp && bi.op != BcOp::Ret && bi.op != BcOp::Throw && b + 1 < nB)
      fn(b + 1);
  };
  const size_t words = (locals.size() + 63) / 64;
  std::vector<u64> use(nB * words), def(nB * words), in(nB * words), out(words);
  for (u32 b = 0; b < nB; b++)
    for (u32 pc = start[b]; pc < start[b + 1]; pc++) {
      const BcInst& bi = p->code[pc];
      if ((bi.op != BcOp::LoadLocal && bi.op != BcOp::StoreLocal) || bi.imm >= nl || cand[bi.imm] == kNone)
        continue;
      const u32 c = cand[bi.imm];
      const size_t w = b * words + c / 64;
      const u64 bit = 1ULL << (c % 64);
      if (bi.op == BcOp::StoreLocal)
        def[w] |= bit;
      else if (!(def[w] & bit))
        use[w] |= bit;
    }
  for (bool more = true; std::exchange(more, false);)
    for (u32 b = nB; b-- > 0;) {
      std::fill(out.begin(), out.end(), 0);
      eachNext(b, [&](u32 to) {
        for (size_t w = 0; w < words; w++)
          out[w] |= in[to * words + w];
      });
      for (size_t w = 0; w < words; w++) {
        const u64 v = use[b * words + w] | (out[w] & ~def[b * words + w]);
        more |= v != in[b * words + w];
        in[b * words + w] = v;
      }
    }
  // A handler sees the value from any place in its try: such locals stay. So does one that a loop has in its table
  // and does not read at its start
  const auto drop = [&](u32 l) {
    if (l < nl)
      cand[l] = kNone;
  };
  for (const BcInst& bi : p->code)
    if (bi.op == BcOp::PushTry && bi.imm < n)
      for (size_t c = 0; c < locals.size(); c++)
        if (in[bbOf[bi.imm] * words + c / 64] >> (c % 64) & 1)
          drop(locals[c]);
  for (const ForLoopHint& h : p->loops)
    for (u32 l : {h.ivLocal, h.boundLocal, h.stepLocal})
      if (l < nl && cand[l] != kNone && (h.headerPc >= n || !(in[bbOf[h.headerPc] * words + cand[l] / 64] >> (cand[l] % 64) & 1)))
        drop(l);
  // A value is a store, or what a local has at the start of a block. Those that meet are one
  const auto eachIn = [&](u32 b, auto&& fn) {
    u32 k = 0;
    for (size_t w = 0; w < words; w++)
      for (u64 v = in[b * words + w]; v; v &= v - 1)
        fn((u32)(w * 64) + (u32)__builtin_ctzll(v), k++);
  };
  std::vector<u32> base(nB), set, cur(locals.size(), kNone);
  for (u32 b = 0; b < nB; b++) {
    base[b] = (u32)set.size();
    eachIn(b, [&](u32, u32) { set.push_back((u32)set.size()); });
  }
  const auto find = [&](u32 x) {
    while (set[x] != x)
      x = set[x] = set[set[x]];
    return x;
  };
  struct Use {
    u32 pc, v, before;  // the value, and for a store the one that it replaces, if that is known
  };
  std::vector<Use> at;
  for (u32 b = 0; b < nB; b++) {
    std::fill(cur.begin(), cur.end(), kNone);
    eachIn(b, [&](u32 c, u32 k) { cur[c] = base[b] + k; });
    for (u32 pc = start[b]; pc < start[b + 1]; pc++) {
      const BcInst& bi = p->code[pc];
      if ((bi.op != BcOp::LoadLocal && bi.op != BcOp::StoreLocal) || bi.imm >= nl || cand[bi.imm] == kNone)
        continue;
      u32& v = cur[cand[bi.imm]];
      const u32 before = v;
      if (bi.op == BcOp::StoreLocal) {
        v = (u32)set.size();
        set.push_back(v);
      }
      at.push_back({pc, v, before});
    }
    eachNext(b, [&](u32 to) {
      eachIn(to, [&](u32 c, u32 k) {
        if (cand[locals[c]] != kNone)
          set[find(cur[c])] = find(base[to] + k);
      });
    });
  }
  // Values of a name that are numbers anyway share a place: nothing would be gained, and many locals cost more
  enum : u8 { kNothing, kInt, kNumber, kBool, kOther };
  const auto join = [](u8 a, u8 b) -> u8 { return !a || a == b ? b : !b ? a : a <= kNumber && b <= kNumber ? kNumber : kOther; };
  std::vector<u8> kind(set.size(), kNothing), vals;
  std::vector<u32> webAt(n, kNone);
  for (const Use& u : at)
    webAt[u.pc] = u.v;
  eachIn(0, [&](u32, u32 k) { kind[find(base[0] + k)] = kOther; });
  for (bool more = true; std::exchange(more, false);)
    for (u32 b = 0; b < nB; b++) {
      vals.clear();
      const auto pop = [&]() -> u8 {
        if (vals.empty())
          return kOther;
        const u8 k = vals.back();
        vals.pop_back();
        return k;
      };
      for (u32 pc = start[b]; pc < start[b + 1]; pc++) {
        const BcInst& bi = p->code[pc];
        switch (bi.op) {
        case BcOp::PushNum: {
          const double d = p->nums[bi.imm];
          vals.push_back(d >= -2147483648.0 && d <= 2147483647.0 && d == (double)(i32)d && (d || !std::signbit(d)) ? kInt : kNumber);
          break;
        }
        case BcOp::LoadLocal: vals.push_back(webAt[pc] == kNone ? (u8)kOther : kind[find(webAt[pc])]); break;
        case BcOp::StoreLocal: {
          const u8 k = pop();
          vals.push_back(k);
          if (webAt[pc] != kNone) {
            u8& to = kind[find(webAt[pc])];
            more |= join(to, k) != to;
            to = join(to, k);
          }
          break;
        }
        case BcOp::BinOp: {
          const u8 y = pop(), x = pop();
          const u32 op = bi.imm;
          if (op >= B_EQ)
            vals.push_back(op <= B_GE ? kBool : kOther);
          else if (op >= B_OR && op <= B_SHR)
            vals.push_back(kInt);
          else if (op != B_ADD || bi.aux || (x <= kNumber && y <= kNumber))
            vals.push_back(op == B_ADD && !bi.aux && (!x || !y) ? kNothing : kNumber);
          else
            vals.push_back(kOther);
          break;
        }
        case BcOp::GetElem: pop(); [[fallthrough]];
        case BcOp::GetProp:
        case BcOp::UnOp:
          pop();
          vals.push_back(kOther);
          break;
        case BcOp::Pop: pop(); break;
        case BcOp::PushVal:
        case BcOp::PushThis:
        case BcOp::LoadUpval:
        case BcOp::LoadGlobal: vals.push_back(kOther); break;
        default: vals.clear(); break;  // what is not known is kOther
        }
      }
    }
  std::map<std::pair<u32, u8>, u32> sameKind;
  for (const Use& u : at) {
    const u32 v = find(u.v);
    if (const u8 k = kind[v]; k == kInt || k == kNumber || k == kBool)
      set[v] = find(sameKind.try_emplace({cand[p->code[u.pc].imm], k}, v).first->second);
  }
  // The value from the start of the function keeps its place, and so does the first one of a local that is no parameter
  std::vector<u32> slot(set.size(), kNone);
  std::vector<bool> taken(nl, false);
  for (u32 l = 0; l < p->nparams && l < nl; l++)
    taken[l] = true;
  eachIn(0, [&](u32 c, u32 k) {
    if (cand[locals[c]] != kNone) {
      slot[find(base[0] + k)] = locals[c];
      taken[locals[c]] = true;
    }
  });
  const auto slotOf = [&](u32 v, u32 l) {
    u32& to = slot[find(v)];
    if (to == kNone)
      to = taken[l] ? p->nlocals++ : l;
    taken[l] = true;
    return to;
  };
  // A new value of a name ends the others, whose places would keep their cells until the function returns. Places that
  // no way to the store has filled since they were cleared are left out: a name may have hundreds of values
  struct Place {
    u32 c, to;
  };
  struct Step {
    u32 b, pc, to;
    bool ends, holds;  // it is a new value, and may be a cell
  };
  std::vector<std::vector<u32>> places(locals.size());
  std::vector<std::vector<Step>> steps(locals.size());
  std::vector<u32> isSplit(locals.size(), 0);
  for (const Use& u : at) {
    BcInst& bi = p->code[u.pc];
    const u32 l = bi.imm, c = cand[l], to = slotOf(u.v, l);
    bi.imm = to;
    bi.aux = 0;
    isSplit[c] |= to != l;
    if (bi.op != BcOp::StoreLocal)
      continue;
    const BcInst& val = p->code[u.pc ? u.pc - 1 : 0];
    const bool holds = val.op != BcOp::PushNum && val.op != BcOp::PushVal && !(val.op == BcOp::BinOp && val.imm >= B_LT && val.imm <= B_GE);
    steps[c].push_back({bbOf[u.pc], u.pc, to, u.before == kNone || find(u.before) != find(u.v), holds});
    if (holds)
      places[c].push_back(to);
  }
  std::vector<Place> all;
  for (u32 c = 0; c < locals.size(); c++)
    if (isSplit[c]) {
      std::vector<u32>& own = places[c];
      if (locals[c] < p->nparams)
        own.push_back(locals[c]);
      std::sort(own.begin(), own.end());
      own.erase(std::unique(own.begin(), own.end()), own.end());
      for (u32 to : own)
        all.push_back({c, to});
    }
  std::map<u32, std::vector<u32>> ended;  // by instruction
  if (!all.empty()) {
    std::vector<u64> fills(nB), clears(nB), full(nB);
    std::vector<u8> isHandler(nB, 0);
    for (const BcInst& bi : p->code)
      if (bi.op == BcOp::PushTry && bi.imm < n)
        isHandler[bbOf[bi.imm]] = 1;
    for (size_t k0 = 0; k0 < all.size(); k0 += 64) {
      const size_t k1 = std::min(all.size(), k0 + 64);
      const auto eachStep = [&](auto&& fn) {
        for (size_t k = k0; k < k1;) {
          const u32 c = all[k].c;
          u64 own = 0;
          const size_t from = k;
          for (; k < k1 && all[k].c == c; k++)
            own |= 1ULL << (k - k0);
          for (const Step& st : steps[c]) {
            u64 bit = 0;
            if (st.holds) {
              const auto end = all.begin() + (ptrdiff_t)k;
              const auto q = std::lower_bound(all.begin() + (ptrdiff_t)from, end, st.to, [](const Place& x, u32 to) { return x.to < to; });
              if (q != end && q->to == st.to)
                bit = 1ULL << ((size_t)(q - all.begin()) - k0);
            }
            fn(st, own, bit);
          }
        }
      };
      std::fill(fills.begin(), fills.end(), 0);
      std::fill(clears.begin(), clears.end(), 0);
      std::fill(full.begin(), full.end(), 0);
      eachStep([&](const Step& st, u64 own, u64 bit) {
        if (st.ends)
          clears[st.b] |= own, fills[st.b] &= ~own;
        fills[st.b] |= bit;
      });
      for (size_t k = k0; k < k1; k++)
        if (all[k].to < p->nparams)
          full[0] |= 1ULL << (k - k0);
      for (u32 b = 0; b < nB; b++)
        if (isHandler[b])
          full[b] = ~0ull;
      for (bool more = true; std::exchange(more, false);)
        for (u32 b = 0; b < nB; b++) {
          const u64 now = (full[b] & ~clears[b]) | fills[b];
          eachNext(b, [&](u32 to) {
            more |= (now & ~full[to]) && to <= b;
            full[to] |= now;
          });
        }
      u32 inBlock = kNone;
      u64 now = 0, last = 0;
      eachStep([&](const Step& st, u64 own, u64 bit) {
        if (st.b != inBlock || own != last)
          now = full[st.b], inBlock = st.b, last = own;
        if (st.ends) {
          for (u64 v = now & own; v; v &= v - 1)
            if (const u32 to = all[k0 + (size_t)__builtin_ctzll(v)].to; to != st.to)
              ended[st.pc].push_back(to);
          now &= ~own;
        }
        now |= bit;
      });
    }
  }
  std::map<std::vector<u32>, u32> known;
  for (auto& [pc, list] : ended) {
    const auto [it, isNew] = known.try_emplace(list, (u32)p->splits.size() + 1);
    if (isNew)
      p->splits.push_back(std::move(list));
    p->code[pc].aux = it->second;
  }
  for (ForLoopHint& h : p->loops)
    for (u32* l : {&h.ivLocal, &h.boundLocal, &h.stepLocal})
      if (const u32 b = h.headerPc < n ? bbOf[h.headerPc] : 0, old = *l; old < nl && cand[old] != kNone)
        eachIn(b, [&](u32 c, u32 k) {
          if (c == cand[old])
            *l = slotOf(base[b] + k, old);
        });
}

bool Compiler::astHasOpKind(const Ast* n, AstKind k) {
  if (!n || atStackEnd() || n->kind == AstKind::Func || n->kind == AstKind::Class)
    return false;
  if (n->kind == k)
    return true;
  if (astHasOpKind(n->a, k) || astHasOpKind(n->b, k) || astHasOpKind(n->c, k) || astHasOpKind(n->d, k))
    return true;
  for (const Ast* ch : n->list)
    if (astHasOpKind(ch, k))
      return true;
  for (const auto& p : n->props())
    if (astHasOpKind(p.keyExpr, k) || astHasOpKind(p.val, k))
      return true;
  for (const auto& v : n->vars())
    if (astHasOpKind(v.init, k) || astHasOpKind(v.pat, k))
      return true;
  return false;
}

[[gnu::noinline, gnu::cold]] void Compiler::validateBlockEarlyErrors(const Ast* blk, const std::unordered_set<std::string>* outerForbid) {
  if (!blk || blk->kind != AstKind::Block)
    return;
  OnFrame<std::unordered_set<std::string>> lexNames(&rt);
  OnFrame<std::unordered_set<std::string>> varNames(&rt);
  OnFrame<std::unordered_set<std::string>> plainFns(&rt);
  bool strict = fc && fc->proto && fc->proto->isStrict;
  auto addLex = [&](const std::string& nm) {
    if (nm.empty())
      return;
    if (strict && isStrictBadIdent(nm))
      rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
    if (!lexNames.insert(nm).second || (outerForbid && outerForbid->count(nm)))
      rt.throwSyntaxError("Identifier '" + nm + "' has already been declared");
  };
  auto addVar = [&](const std::string& nm) {
    if (nm.empty())
      return;
    if (strict && isStrictBadIdent(nm))
      rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
    varNames.insert(nm);
  };
  for (const Ast* s : blk->list) {
    if (!s)
      continue;
    if (s->kind == AstKind::VarDecl) {
      bool isLex = (s->op != T_VAR);
      for (const auto& v : s->vars())
        if (v.pat)
          forEachPatName(v.pat, [&](const std::string& nm) { isLex ? addLex(nm) : addVar(nm); });
        else if (isLex)
          addLex(v.name);
        else
          addVar(v.name);
    } else if (s->kind == AstKind::Class && !s->str.empty()) {
      addLex(s->str);
    } else if (s->kind == AstKind::Func && !s->str.empty()) {
      if (strict && isStrictBadIdent(s->str))
        rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
      // In a block a function is like `let`, but sloppy code can have several plain ones with the same name
      if (!fc || !inBlockScope())
        varNames.insert(s->str);
      else if (const bool plain = !strict && !s->isGen && !s->isAsync; !plain || !plainFns.count(s->str)) {
        addLex(s->str);
        if (plain)
          plainFns.insert(s->str);
      }
    }
  }
  if (!lexNames.empty()) {
    for (const std::string& vn : varNames)
      if (lexNames.count(vn))
        rt.throwSyntaxError("Identifier '" + vn + "' has already been declared");
    OnFrame<std::vector<std::string>> nestedVars(&rt);
    for (const Ast* s : blk->list)
      if (s && s->kind != AstKind::VarDecl && s->kind != AstKind::Func && s->kind != AstKind::Class)
        hoistVarDecls(s, nestedVars, 0, false);
    for (const std::string& vn : nestedVars)
      if (lexNames.count(vn))
        rt.throwSyntaxError("Identifier '" + vn + "' has already been declared");
  }
}

// The names of `let` and `const` in the head of a loop: each once, and no `var` in the body
void Compiler::checkLoopNames(const Ast* s, const Ast* body) {
  OnFrame<std::unordered_set<std::string>> names(&rt);
  auto add = [&](const std::string& nm) {
    if (!names.insert(nm).second)
      rt.throwSyntaxError("Identifier '" + nm + "' has already been declared");
  };
  const auto addItem = [&](const Ast* pat, const std::string& name) { pat ? forEachPatName(pat, add) : add(name); };
  if (s->kind != AstKind::For)
    addItem(s->c, s->str);
  else
    for (const auto& v : s->a->vars())
      addItem(v.pat, v.name);
  OnFrame<std::vector<std::string>> vars(&rt);
  hoistVarDecls(body, vars, 0, false);
  for (const std::string& nm : vars)
    if (names.count(nm))
      rt.throwSyntaxError("Identifier '" + nm + "' has already been declared");
}

void Compiler::emitLoadLiveImport(const FnCtx::LiveImportRef& ref) {
  emitLoadVar(resolveVar(ref.modVar));
  if (ref.isNamespace)
    return;
  if (ref.isDefault) {
    emit(BcOp::GetProp, addPropIC(rt.propEsModule));
    u32 jf = emit(BcOp::JmpFalse);
    emitLoadVar(resolveVar(ref.modVar));
    emit(BcOp::GetProp, addPropIC(rt.propDefault));
    u32 je = emit(BcOp::Jmp);
    patch(jf, curPc());
    emitLoadVar(resolveVar(ref.modVar));
    patch(je, curPc());
    return;
  }
  emit(BcOp::GetProp, addPropIC(ref.propId));
}

void Compiler::emitLiveExportGetter(const std::string& expName, const std::string& locName) {
  JSProto* gp = newProto("<get " + expName + ">");
  if (const FnCtx::LiveImportRef* li = findLiveImport(locName)) {
    VarRef mvr = resolveVar(li->modVar);
    auto emitModLoad = [&]() {
      if (mvr.kind == VarKind::Cell || mvr.kind == VarKind::Upval) {
        if (gp->upvalDescs.empty())
          gp->upvalDescs.push_back(UpvalDesc{mvr.kind == VarKind::Cell, mvr.idx});
        gp->code.push_back(BcInst{BcOp::LoadUpval, 0, 0});
      } else {
        gp->code.push_back(BcInst{BcOp::LoadGlobal, mvr.idx, 0});
      }
    };
    auto addGpPropIC = [&](u32 pid) -> u32 {
      u32 idx = (u32)gp->propICs.size();
      PropIC ic;
      ic.propId = pid;
      gp->propICs.push_back(std::move(ic));
      return idx;
    };
    emitModLoad();
    if (li->isDefault) {
      gp->code.push_back(BcInst{BcOp::GetProp, addGpPropIC(rt.propEsModule), 0});
      u32 jf = (u32)gp->code.size();
      gp->code.push_back(BcInst{BcOp::JmpFalse, 0, 0});
      emitModLoad();
      gp->code.push_back(BcInst{BcOp::GetProp, addGpPropIC(rt.propDefault), 0});
      u32 je = (u32)gp->code.size();
      gp->code.push_back(BcInst{BcOp::Jmp, 0, 0});
      gp->code[jf].imm = (u32)gp->code.size();
      emitModLoad();
      gp->code[je].imm = (u32)gp->code.size();
    } else if (!li->isNamespace) {
      gp->code.push_back(BcInst{BcOp::GetProp, addGpPropIC(li->propId), 0});
    }
    gp->code.push_back(BcInst{BcOp::Ret, 0, 0});
  } else {
    VarRef vr = resolveVar(locName);
    if (vr.kind == VarKind::Cell || vr.kind == VarKind::Upval) {
      gp->upvalDescs.push_back(UpvalDesc{vr.kind == VarKind::Cell, vr.idx});
      gp->code.push_back(BcInst{BcOp::LoadUpval, 0, 0});
      if ((vr.kind == VarKind::Cell && vr.idx < fc->localIsLexical.size() && fc->localIsLexical[vr.idx]) ||
          (vr.kind == VarKind::Upval && vr.idx < fc->upvalMayTdz.size() && fc->upvalMayTdz[vr.idx]))
        gp->code.push_back(BcInst{BcOp::CheckTdz, 0, 0});
    } else if (vr.kind == VarKind::Global) {
      gp->code.push_back(BcInst{BcOp::LoadGlobal, vr.idx, 0});
    } else {
      emitLoadVar(exportsVar());
      emitLoadVar(vr);
      emit(BcOp::SetProp, addPropIC(rt.internProp(expName)));
      emit(BcOp::Pop);
      return;
    }
    gp->code.push_back(BcInst{BcOp::Ret, 0, 0});
  }
  u32 subIdx = (u32)fc->proto->subProtos.size();
  fc->proto->subProtos.push_back(gp);
  emitNative(natDefineLiveExport);
  emitLoadVar(exportsVar());
  emitVal(fromPtr(TAG_STR, rt.newString(expName, true)));
  emit(BcOp::Closure, subIdx);
  emit(BcOp::CallVal, addCallIC(), 3);
  emit(BcOp::Pop);
}

void Compiler::emitReexportGetter(const std::string& expName, const std::string& modVar, const std::string& srcProp, bool isNamespace) {
  JSProto* gp = newProto("<get " + expName + ">");
  VarRef mvr = resolveVar(modVar);
  auto emitModLoad = [&]() {
    if (mvr.kind == VarKind::Cell || mvr.kind == VarKind::Upval) {
      if (gp->upvalDescs.empty())
        gp->upvalDescs.push_back(UpvalDesc{mvr.kind == VarKind::Cell, mvr.idx});
      gp->code.push_back(BcInst{BcOp::LoadUpval, 0, 0});
    } else {
      gp->code.push_back(BcInst{BcOp::LoadGlobal, mvr.idx, 0});
    }
  };
  auto addGpPropIC = [&](u32 pid) -> u32 {
    u32 idx = (u32)gp->propICs.size();
    PropIC ic;
    ic.propId = pid;
    gp->propICs.push_back(std::move(ic));
    return idx;
  };
  emitModLoad();
  if (!isNamespace) {
    if (srcProp == "default") {
      gp->code.push_back(BcInst{BcOp::GetProp, addGpPropIC(rt.propEsModule), 0});
      u32 jf = (u32)gp->code.size();
      gp->code.push_back(BcInst{BcOp::JmpFalse, 0, 0});
      emitModLoad();
      gp->code.push_back(BcInst{BcOp::GetProp, addGpPropIC(rt.propDefault), 0});
      u32 je = (u32)gp->code.size();
      gp->code.push_back(BcInst{BcOp::Jmp, 0, 0});
      gp->code[jf].imm = (u32)gp->code.size();
      emitModLoad();
      gp->code[je].imm = (u32)gp->code.size();
    } else {
      gp->code.push_back(BcInst{BcOp::GetProp, addGpPropIC(rt.internProp(srcProp)), 0});
    }
  }
  gp->code.push_back(BcInst{BcOp::Ret, 0, 0});
  u32 subIdx = (u32)fc->proto->subProtos.size();
  fc->proto->subProtos.push_back(gp);
  emitNative(natDefineLiveExport);
  emitLoadVar(exportsVar());
  emitVal(fromPtr(TAG_STR, rt.newString(expName, true)));
  emit(BcOp::Closure, subIdx);
  emit(BcOp::CallVal, addCallIC(), 3);
  emit(BcOp::Pop);
}

void Compiler::declareFn(const std::string& name) {
  bool varGlobal = isVarGlobal(name), inBlock = inBlockScope();
  if (varGlobal && !inBlock) {
    rt.internScopeGlobal(name);
  } else if (!inBlock && isEvalVar(name)) {
    return;
  } else if (inBlock ? !fc->scopes.back().count(name) : findLocalIn(fc, name) < 0) {
    bool cap = shouldBox(name);
    u32 slot = allocLocal(name, cap);
    if (cap)
      emit(BcOp::AllocUpval, slot);
  }
}

// ECMA-262 B.3.2.2: a function declaration in a sloppy block, when evaluated, also assigns the `var` of its name
void Compiler::emitBlockFnVar(const Ast* fn) {
  if (!fc->blockFns.count(fn))
    return;
  if (!isVarGlobal(fn->str)) {
    emitLoadVar(resolveVar(fn->str));
    emitStoreFnVar(fn->str);
    return;
  }
  u32 gid = rt.internScopeGlobal(fn->str);
  if (gid < rt.globalIsConst.size() && rt.globalIsConst[gid])
    return;
  emitLoadVar(resolveVar(fn->str));
  emitStoreDeclGlobal(gid);
  emit(BcOp::Pop);
}

void Compiler::hoistBlockDecls(const Ast* blk) {
  if (!blk || blk->kind != AstKind::Block)
    return;
  validateBlockEarlyErrors(blk);
  for (const Ast* s : blk->list)
    if (const Ast* fn = isHoistedFn(s))
      declareFn(fn->str);
  // Pre-declare all block-scoped lexical (let/const/using/class) bindings for TDZ & hoisting!
  if (!fc->scopes.empty()) {
    // Identifiers in the statements before `seenStmts` and in the first `seenVars` parts of that one
    std::unordered_set<std::string_view> seen;
    size_t seenStmts = 0, seenVars = 0;
    auto own = [](const Ast* s) { return s->kind == AstKind::Export && s->a ? s->a : s; };
    auto seeUpTo = [&](size_t stmt, size_t var) {
      for (; seenStmts <= stmt; seenStmts++, seenVars = 0) {
        const Ast* s = own(blk->list[seenStmts]);
        if (s->kind != AstKind::VarDecl) {
          if (std::exchange(seenVars, 1) == 0)
            ownIdents(s, seen);
        } else {
          for (const size_t end = seenStmts == stmt ? var + 1 : s->vars().size(); seenVars < end; seenVars++) {
            ownIdents(s->vars()[seenVars].init, seen);
            patIdents(s->vars()[seenVars].pat, seen);
          }
        }
        if (seenStmts == stmt)
          return;
      }
    };
    auto preDeclLex = [&](const std::string& nm, bool isConst, size_t stmt, size_t var) {
      if (nm.empty() || fc->scopes.back().count(nm) || isModuleName(nm, false))
        return;
      bool cap = shouldBox(nm);
      u32 slot = allocLocal(nm, cap, isConst, true, false);
      if (cap) {
        emit(BcOp::AllocUpval, slot);
        emitVal(JS_TDZ);
        emit(BcOp::StoreCell, slot);
        emit(BcOp::Pop);
      } else {
        seeUpTo(stmt, var);
        if (seen.count(nm)) {
          emitVal(JS_TDZ);
          emit(BcOp::StoreLocal, slot);
          emit(BcOp::Pop);
        }
      }
    };
    for (size_t si = 0; si < blk->list.size(); si++) {
      const Ast* s = own(blk->list[si]);
      if (s->kind == AstKind::Class && !s->str.empty()) {
        preDeclLex(s->str, false, si, 0);
      } else if (s->kind == AstKind::VarDecl && s->op != T_VAR) {
        bool isConst = (s->op == T_CONST || s->op == T_USING || s->op == T_AWAIT_USING);
        for (size_t k = 0; k < s->vars().size(); k++)
          if (const auto& vi = s->vars()[k]; vi.pat)
            forEachPatName(vi.pat, [&](const std::string& nm) { preDeclLex(nm, isConst, si, k); });
          else if (!vi.name.empty())
            preDeclLex(vi.name, isConst, si, k);
      }
    }
  }
  // Pre-register ES module import & re-export module slots before hoisted functions & exports (ECMA-262 §16.2.1.6.4)
  bool hasEsmDecls = false;
  for (const Ast* s : blk->list) {
    if (s->kind == AstKind::Import) {
      hasEsmDecls = true;
      if (s->imports().empty())
        continue;
      std::string modVar = "__imp_" + std::to_string(importSeq++);
      fc->preImpModVars[s] = modVar;
      if (!fc->isGlobal) {
        u32 modS = allocLocal(modVar, true);
        emit(BcOp::AllocUpval, modS);
      }
      for (const auto& sp : s->imports())
        fc->liveImports[sp.local] = FnCtx::LiveImportRef{modVar, sp.isNamespace ? 0u : rt.internProp(sp.imported),
                                                         sp.isDefault, sp.isNamespace};
    } else if (s->kind == AstKind::Export) {
      hasEsmDecls = true;
      if (!s->str.empty()) {
        std::string modVar = "__imp_" + std::to_string(importSeq++);
        fc->preImpModVars[s] = modVar;
        if (!fc->isGlobal) {
          u32 modS = allocLocal(modVar, true);
          emit(BcOp::AllocUpval, modS);
        }
      }
    }
  }
  // Emit hoisted function declarations first so mutual recursion & circular ESM imports work
  for (const Ast* s : blk->list) {
    if (const Ast* fn = isHoistedFn(s)) {
      compileFuncExpr(fn);
      if (atGlobalScope())
        emitStoreDeclGlobal(rt.internScopeGlobal(fn->str));
      else
        emitStoreVar(resolveVar(fn->str));
      emit(BcOp::Pop);
    }
  }
  if (hasEsmDecls) {
    // Phase 1 (ECMA-262 §16.2.1.6.4): Register all live export bindings BEFORE evaluating imports
    // so circular dependencies immediately see hoisted functions and live export getters!
    for (const Ast* s : blk->list) {
      if (s->kind != AstKind::Export)
        continue;
      if (s->flag) {
        if (s->a && s->a->kind == AstKind::Func && !s->a->str.empty()) {
          emitLoadVar(exportsVar());
          emitVal(JS_TRUE);
          emit(BcOp::SetProp, addPropIC(rt.propEsModule));
          emit(BcOp::Pop);
          emitLiveExportGetter("default", s->a->str);
          fc->preEmittedEsm.insert(s);
        }
        continue;
      }
      if (!s->str.empty()) {
        const std::string& modVar = fc->preImpModVars[s];
        if (!s->imports().empty())
          for (const auto& sp : s->imports())
            emitReexportGetter(sp.imported, modVar, sp.local, false);
        else if (!s->str2().empty())
          emitReexportGetter(s->str2(), modVar, "", true);
        continue;
      }
      if (!s->imports().empty()) {
        for (const auto& sp : s->imports())
          emitLiveExportGetter(sp.imported, sp.local);
        fc->preEmittedEsm.insert(s);
        continue;
      }
      if (s->a && s->a->kind == AstKind::VarDecl) {
        for (const auto& vi : s->a->vars())
          if (vi.pat)
            forEachPatName(vi.pat, [&](const std::string& nm) { emitLiveExportGetter(nm, nm); });
          else if (!vi.name.empty())
            emitLiveExportGetter(vi.name, vi.name);
        continue;
      }
      if (s->a && s->a->kind == AstKind::Class && !s->a->str.empty()) {
        emitLiveExportGetter(s->a->str, s->a->str);
        continue;
      }
      if (s->a && s->a->kind == AstKind::Func && !s->a->str.empty()) {
        emitLiveExportGetter(s->a->str, s->a->str);
        fc->preEmittedEsm.insert(s);
        continue;
      }
    }
    // Phase 2 (ECMA-262 §16.2.1.5.3): Evaluate all static imports & re-export sources before module body statements
    for (const Ast* s : blk->list) {
      if (s->kind == AstKind::Import) {
        emitLoadVar(resolveVar("__rv_esm_import"));
        emitVal(fromPtr(TAG_STR, rt.newString(s->str, true)));
        emit(BcOp::CallVal, addCallIC(), 1);
        auto pit = fc->preImpModVars.find(s);
        if (pit != fc->preImpModVars.end()) {
          if (fc->isGlobal)
            emit(BcOp::StoreGlobal, rt.internScopeGlobal(pit->second), STORE_INIT);
          else
            emitStoreVar(resolveVar(pit->second));
        }
        emit(BcOp::Pop);
        fc->preEmittedEsm.insert(s);
      } else if (s->kind == AstKind::Export && !s->str.empty()) {
        emitLoadVar(resolveVar("__rv_esm_import"));
        emitVal(fromPtr(TAG_STR, rt.newString(s->str, true)));
        emit(BcOp::CallVal, addCallIC(), 1);
        const std::string& modVar = fc->preImpModVars[s];
        if (fc->isGlobal)
          emit(BcOp::StoreGlobal, rt.internScopeGlobal(modVar), STORE_INIT);
        else
          emitStoreVar(resolveVar(modVar));
        emit(BcOp::Pop);
        if (s->imports().empty() && s->str2().empty()) {
          emitNative(natExportStar);
          emitLoadVar(exportsVar());
          emitLoadVar(resolveVar(modVar));
          emit(BcOp::CallVal, addCallIC(), 2);
          emit(BcOp::Pop);
        }
        fc->preEmittedEsm.insert(s);
      }
    }
  }
}

bool Compiler::hasUseStrictDirective(const Ast* blk) {
  if (!blk || blk->kind != AstKind::Block)
    return false;
  for (const Ast* s : blk->list) {
    if (s->kind == AstKind::ExprStmt && s->a && s->a->kind == AstKind::Str) {
      if (s->a->flag)
        return true;
      continue;
    }
    break;
  }
  return false;
}

bool Compiler::findTopLevelAwait(const Ast* n, bool yield) {
  if (!n || atStackEnd())
    return false;
  if (yield ? n->kind == AstKind::Yield : isAwaitNode(n))
    return true;
  if (n->kind == AstKind::Func)
    return false;
  if (n->kind == AstKind::Class) {
    if (findTopLevelAwait(n->a, yield))
      return true;
    for (const auto& m : n->methods())
      if (findTopLevelAwait(m.keyExpr, yield))
        return true;
    return false;
  }
  if (findTopLevelAwait(n->a, yield) || findTopLevelAwait(n->b, yield) || findTopLevelAwait(n->c, yield) || findTopLevelAwait(n->d, yield))
    return true;
  for (const Ast* ch : n->list)
    if (findTopLevelAwait(ch, yield))
      return true;
  for (const auto& p : n->props())
    if (findTopLevelAwait(p.keyExpr, yield) || findTopLevelAwait(p.val, yield))
      return true;
  for (const auto& v : n->vars())
    if (findTopLevelAwait(v.pat, yield) || findTopLevelAwait(v.init, yield))
      return true;
  return false;
}

[[gnu::noinline, gnu::cold]] JSProto* Compiler::compileEval(const Ast* prog, const std::vector<std::string>& envNames, bool parentStrict, bool parentGlobal,
                                                  const std::unordered_set<std::string>& localEnvNames,
                                                  const std::unordered_set<std::string>& lexEnvNames,
                                                  const EvalSite* site, const EvalVars* evalVars,
                                                  const std::vector<Upval*>& envCells) {
  const auto* privEnv = site ? &site->privPids : nullptr;
  const OnFrame<NewProtos> newProtos(&rt, rt);
  JSProto* evalP = newProgram("__eval__", prog);
  evalP->isStrict = parentStrict || hasUseStrictDirective(prog);
  if (!evalP->isStrict && !lexEnvNames.empty()) {
    OnFrame<std::vector<std::string>> hvars(&rt);
    hoistVarDecls(prog, hvars, 0, true);
    for (const auto& vn : hvars)
      if (lexEnvNames.count(vn))
        rt.throwSyntaxError("Identifier '" + vn + "' has already been declared");
  }
  bool pushedPriv = false;
  if (privEnv && !privEnv->empty()) {
    classScopes.push_back(ClassScope{*privEnv});
    pushedPriv = true;
  }
  OnFrame<FnCtx> root(&rt);
  root.proto = evalP;
  root.isEval = true;
  root.evalParentGlobal = parentGlobal;
  root.evalLocalUpvals = localEnvNames;
  if (site && !site->withs.empty() && !(evalVars && evalVars->skip && site->withs.size() == 1))
    root.evalSite = site;
  root.evalVars = evalVars;
  root.boxAllLocals = hasDirectEval(prog);
  root.scopes.emplace_back();
  for (u32 i = 0; i < (u32)envNames.size(); i++)
    root.upvalMap[envNames[i]] = i;
  root.upvalIsConst.resize(envNames.size());
  for (const Upval* uv : envCells)
    root.upvalMayTdz.push_back(uv->val == JS_TDZ);
  if (site)
    for (const EvalBinding& b : site->bindings)
      if (b.isConst)
        if (const auto at = std::find(envNames.begin(), envNames.end(), b.name); at != envNames.end())
          root.upvalIsConst[(size_t)(at - envNames.begin())] = b.isConst;
  useNumbers(prog, root);
  root.prog = prog;
  fc = &root;
  if (parentGlobal && !evalP->isStrict)
    planGlobalVars(prog, false, localEnvNames, lexEnvNames);
  if (evalP->isStrict) {
    OnFrame<std::vector<std::string>> own(&rt);
    hoistVarDecls(prog, own);
    for (const std::string& nm : own)
      if (!root.scopes[0].count(nm)) {
        const bool cap = shouldBox(nm);
        const u32 slot = allocLocal(nm, cap);
        if (cap)
          emit(BcOp::AllocUpval, slot);
      }
  }
  root.evalResSlot = allocLocal();
  emitVal(JS_UNDEF);
  emit(BcOp::StoreLocal, root.evalResSlot);
  emit(BcOp::Pop);
  if (!parentGlobal || evalP->isStrict)
    noteBlockFns(prog, [&](const std::string& nm) { return lexEnvNames.count(nm) != 0; }, [](const std::string&) {});
  compileBlockBody(prog, true);
  emit(BcOp::LoadLocal, root.evalResSlot);
  emit(BcOp::Ret);
  fc = nullptr;
  if (pushedPriv)
    classScopes.pop_back();
  finish(evalP);
  makeGlobals();
  return evalP;
}

// ECMA-262 16.1.7 GlobalDeclarationInstantiation
void Compiler::planGlobals(const Ast* prog) {
  const auto add = [&](const std::string& nm, bool isConst) {
    const u32 gid = rt.internScopeGlobal(nm);
    if (rt.globalLexical[gid] || rt.globalIsFixed(gid))
      rt.throwSyntaxError("Identifier '" + nm + "' has already been declared");
    newLexicals[gid] = isConst;
  };
  for (const Ast* st : prog->list) {
    if (st->kind == AstKind::Export && st->a)
      st = st->a;
    if (st->kind == AstKind::Class && !st->str.empty())
      add(st->str, false);
    else if (st->kind == AstKind::VarDecl && st->op != T_VAR)
      for (const auto& v : st->vars()) {
        if (v.pat)
          forEachPatName(v.pat, [&](const std::string& nm) { add(nm, st->op != T_LET); });
        else
          add(v.name, st->op != T_LET);
      }
  }
  planGlobalVars(prog, true, {}, {});
}

// The functions and variables of a script or, with names of its surroundings, of eval code
void Compiler::planGlobalVars(const Ast* prog, bool stays, const std::unordered_set<std::string>& locals, const std::unordered_set<std::string>& lexical) {
  OnFrame<std::vector<std::string>> vars(&rt);
  for (const Ast* st : prog->list)
    if (const Ast* fn = isHoistedFn(st); fn && !locals.count(fn->str)) {
      const u32 gid = rt.internScopeGlobal(fn->str);
      rt.declareGlobalFn(gid, stays, false);
      newGlobals.push_back({gid, true, stays});
    }
  hoistVarDecls(prog, vars, 0, true);
  for (const std::string& nm : vars) {
    const u32 gid = rt.internScopeGlobal(nm);
    if (rt.globalLexical[gid])
      rt.throwSyntaxError("Identifier '" + nm + "' has already been declared");
    if (locals.count(nm))
      continue;
    rt.declareGlobalVar(gid, stays, false);
    newGlobals.push_back({gid, false, stays});
  }
  // B.3.2.2 and B.3.2.3: functions of blocks have a variable where that is possible
  noteBlockFns(prog, [&](const std::string& nm) { return lexical.count(nm) || (!locals.count(nm) && !rt.canDeclareGlobalFn(rt.internScopeGlobal(nm))); },
               [&](const std::string& nm) {
                 if (!locals.count(nm))
                   newGlobals.push_back({rt.internScopeGlobal(nm), false, stays});
               });
}

JSProto* Compiler::compileProgram(const Ast* prog, bool returnLastExpr) {
  const OnFrame<NewProtos> newProtos(&rt, rt);
  JSProto* mainP = newProgram("__main__", prog);
  mainP->isStrict = hasUseStrictDirective(prog);
  mainP->isAsync = hasTopLevelAwait(prog);
  OnFrame<FnCtx> root(&rt);
  root.proto = mainP;
  root.isGlobal = true;
  root.prog = prog;
  fc = &root;
  if (returnLastExpr) {
    root.evalResSlot = allocLocal();
    emitVal(JS_UNDEF);
    emit(BcOp::StoreLocal, root.evalResSlot);
    emit(BcOp::Pop);
  }
  planGlobals(prog);
  compileBlockBody(prog, true);
  if (returnLastExpr)
    emit(BcOp::LoadLocal, root.evalResSlot);
  else
    emitVal(JS_UNDEF);
  emit(BcOp::Ret);
  fc = nullptr;
  finish(mainP);
  makeGlobals();
  return mainP;
}

// Sloppy functions called without an object have globalThis: that of their script
void Compiler::emitPushThis() {
  if (fc->isGlobal && rt.compileScope)
    return emitProgramThis();
  emit(BcOp::PushThis);
  if (!rt.compileScope || fc->proto->isStrict)
    return;
  emit(BcOp::Dup);
  emitVal(rt.globalThisVal);
  emit(BcOp::BinOp, B_SEQ);
  const u32 jKeep = emit(BcOp::JmpFalse);
  emit(BcOp::Pop);
  emitProgramThis();
  patch(jKeep, curPc());
}

// The object that super() gave is on the stack and becomes `this`
void Compiler::emitBindThis() {
  if (checksSuper()) {
    const VarRef called = resolveVar("<super.called>");
    emitLoadVar(called);
    const u32 jFirst = emit(BcOp::JmpFalse);
    emitNative([](JSRuntime* r, JSVal, const JSVal*, u32) -> JSVal { r->throwRefError("Super constructor may only be called once"); });
    emit(BcOp::CallVal, addCallIC(), 0);
    emit(BcOp::Pop);
    patch(jFirst, curPc());
    emitVal(JS_TRUE);
    emitStoreVar(called);
    emit(BcOp::Pop);
  }
  const VarRef tr = resolveVar("<this>");
  if (tr.kind != VarKind::Global)
    emitStoreVar(tr);
}

// `methods`: the variable with the private methods and accessors, which initializers can call
void Compiler::emitInstanceFields(const std::vector<FieldInit>& fields, const std::string& methods, u32 brand) {
  if (!methods.empty()) {
    emitLoadThis();
    emitLoadVar(resolveVar(methods));
    emit(BcOp::SetProp, addPropIC(brand, PRIV_DEFINE));
    emit(BcOp::Pop);
  }
  for (const auto& fi : fields) {
    const MethodDef& m = *fi.def;
    emitLoadThis();
    if (m.isPrivate) {
      if (m.fn)
        compileExpr(m.fn);
      else
        emitVal(JS_UNDEF);
      emit(BcOp::SetProp, addPropIC(classScopes.back().privPids[m.name].pid, PRIV_DEFINE));
    } else if (!fi.computedKeyVar.empty()) {
      emitLoadVar(resolveVar(fi.computedKeyVar));
      if (isAnon(m.fn, AstKind::Class))
        classKeys[m.fn].var = fi.computedKeyVar;
      if (m.fn)
        compileExpr(m.fn);
      else
        emitVal(JS_UNDEF);
      emit(BcOp::DefAccessorDyn, 3u | namesFunc(m.fn));
    } else {
      if (m.fn)
        compileExpr(m.fn);
      else
        emitVal(JS_UNDEF);
      emit(BcOp::SetProp, addPropIC(rt.internProp(m.name), FIELD_DEFINE));
    }
    emit(BcOp::Pop);
  }
}

// ECMA-262 §15.7.14: Class field initializers execute in a FunctionEnvironment whose
// outer environment is the class scope (NOT the constructor's parameter/body scope), so
// constructor parameters (e.g. `class e { #x = e.defaultProps; constructor(e) {} }`)
// never shadow the class binding or outer lexical variables.
[[gnu::noinline, gnu::cold]] void Compiler::compileInstanceFieldsClosure(const std::vector<FieldInit>& fields, const std::string& cPrefix,
                                                               const std::string& methods, u32 brand) {
  JSProto* p = newProto(cPrefix + ".<init>");
  p->fileName = rt.currentParseFile;
  p->isStrict = true;
  p->isMethod = true;
  OnFrame<FnCtx> ctx(&rt);
  ctx.parent = fc;
  ctx.proto = p;
  ctx.isGlobal = false;
  ctx.isArrow = false;
  ctx.scopes.emplace_back();
  for (const auto& fi : fields) {
    if (fi.def->fn) {
      if (hasDirectEval(fi.def->fn))
        ctx.boxAllLocals = true;
      collectRefs(fi.def->fn, ctx.capturedNames, false);
    }
  }
  FnCtx* saved = fc;
  fc = &ctx;
  if (ctx.boxAllLocals || ctx.captures("<this>")) {
    ctx.thisCellSlot = allocLocal("<this>", true);
    emit(BcOp::AllocUpval, ctx.thisCellSlot);
    emitPushThis();
    emit(BcOp::StoreCell, ctx.thisCellSlot);
    emit(BcOp::Pop);
  }
  if (ctx.boxAllLocals) {
    const u32 ns = allocLocal("<new.target>", true);
    emit(BcOp::AllocUpval, ns);
    emitVal(JS_UNDEF);
    emit(BcOp::StoreCell, ns);
    emit(BcOp::Pop);
  }
  emitInstanceFields(fields, methods, brand);
  emitVal(JS_UNDEF);
  emit(BcOp::Ret);
  fc = saved;
  finish(p);
  u32 pidx = (u32)fc->proto->subProtos.size();
  fc->proto->subProtos.push_back(p);
  emit(BcOp::Closure, pidx);
}

// `fixed`: the variables of the function around `child` that are set once; direct: they are its locals, and not what it
// captured itself. once: that function runs once
void Compiler::markConstUpvals(JSProto* child, const std::vector<bool>& fixed, bool direct, bool once) {
  rt.checkStack();
  OnFrame<std::vector<bool>> childFixed(&rt, child->upvalDescs.size(), false);
  bool any = false;
  for (size_t u = 0; u < child->upvalDescs.size(); u++) {
    const UpvalDesc d = child->upvalDescs[u];
    if (d.inLocal != direct || d.idx >= fixed.size() || !fixed[d.idx])
      continue;
    childFixed[u] = any = true;
    if (u < 64) {
      child->constUpvalMask |= (1ULL << u);
      if (once)
        child->iifeConstUpvalMask |= (1ULL << u);
    }
  }
  if (!any)
    return;
  for (JSProto* gc : child->subProtos)
    if (gc && gc->evalSites.empty())
      markConstUpvals(gc, childFixed, false, once);
}

// `init` makes the hoisted functions of a module, `body` runs it. Both get a cell for each of their upvalDescs, which
// are numbers in `names`
[[gnu::noinline, gnu::cold]] void Compiler::compileModule(const Ast* prog, std::vector<ModuleName>& names, JSProto*& init, JSProto*& body) {
  const OnFrame<NewProtos> newProtos(&rt, rt);
  OnFrame<FnCtx> env(&rt);
  env.proto = newProgram("<module>", prog);
  env.proto->isStrict = true;
  env.scopes.emplace_back();
  fc = &env;
  for (const ModuleName& n : names) {
    const u32 slot = allocLocal(n.name, true, false, n.lexical, n.ready);
    env.localIsConst[slot] = n.isConst;
  }
  moduleNameSet.assign(names.size(), false);

  // What is left of the statements without import and export. Hoisted functions that others see are made by `init`
  OnFrame<std::deque<Ast>> made(&rt);
  OnFrame<std::vector<const Ast*>> fns(&rt);
  const bool waits = hasTopLevelAwait(prog);
  Ast rest = *prog;
  rest.list = {};
  for (Ast* st : prog->list) {
    Ast* d = st;
    if (st->kind == AstKind::Import)
      continue;
    if (st->kind == AstKind::Export) {
      if (!(d = st->a))
        continue;
      if (st->flag && !(st->flag2 && (d->kind == AstKind::Func || !d->str.empty()))) {
        Ast& v = made.emplace_back(*st);  // const *default* = value
        v.kind = AstKind::VarDecl;
        v.flag = v.flag2 = false;
        v.op = T_CONST;
        v.a = nullptr;
        v.ext = mem.make<AstExtra>();
        v.ext->vars.add(mem, VarItem{text("*default*"), nullptr, d});
        d = &v;
      }
    }
    if (d->kind == AstKind::Func && (st->flag || env.scopes[0].count(d->str)))
      fns.push_back(d);
    else
      rest.list.add(mem, d);
  }

  init = newProto("<module init>");
  init->held = true;
  init->fileName = rt.currentParseFile;
  init->sourceBuf = prog->srcBuf();
  init->isStrict = true;
  {
    OnFrame<FnCtx> ctx(&rt);
    ctx.parent = &env;
    ctx.proto = init;
    ctx.scopes.emplace_back();
    fc = &ctx;
    for (const Ast* f : fns) {
      compileFuncExpr(f);
      const std::string& name = f->str.empty() ? "*default*" : f->str.s();
      emit(BcOp::StoreUpval, (u32)resolveUpvalIn(fc, name));
      emit(BcOp::Pop);
      moduleNameSet[env.scopes[0].at(name)] = true;
    }
    emitVal(JS_UNDEF);
    emit(BcOp::Ret);
    fc = &env;
    init->shrinkVectors();
  }

  Ast run = rest;
  run.kind = AstKind::Func;
  run.list = {};
  run.flag = true;
  run.isAsync = waits;
  run.a = &rest;
  AstExtra runExt;
  runExt.src = prog->ext->src;
  runExt.srcLen = (u32)prog->srcBuf()->size();
  runExt.str2 = text("<module>");
  run.ext = &runExt;
  nextIsModuleBody = true;
  body = compileFuncBody(&run, false, {}, {}, false, true);
  moduleBody = nullptr;

  OnFrame<std::vector<bool>> fixed(&rt, names.size());
  for (size_t i = 0; i < names.size(); i++)
    fixed[i] = names[i].fixed = names[i].isImport ? neverChanges(names[i].isConst) : !env.localReassigned[i];
  for (JSProto* p : {init, body}) {
    p->constUpvalMask = p->iifeConstUpvalMask = 0;  // it sets them itself
    OnFrame<std::vector<bool>> up(&rt, p->upvalDescs.size());
    for (size_t u = 0; u < up.size(); u++)
      up[u] = fixed[p->upvalDescs[u].idx];
    if (p->evalSites.empty())
      for (JSProto* sub : p->subProtos)
        if (sub && sub->evalSites.empty())
          markConstUpvals(sub, up, false, true);
  }
  fc = nullptr;
}

[[gnu::noinline, gnu::cold]] JSProto* Compiler::compileFuncBody(const Ast* fnAst, bool isCtor,
                                                      const std::string& baseFieldsInitVar,
                                                      const std::string& derivedFieldsInitVar,
                                                      bool isDerivedCtor, bool isIife,
                                                      JSProto* reuseProto,
                                                      const LazyFuncInfo* lazyInfo) {
  // Handle lazily pre-parsed function bodies: defer AST & bytecode compilation until first call!
  if (const LazyBody* lb = fnAst->lazy(); lb && !fnAst->a) {
    bool outerStrict = (fc && fc->proto && fc->proto->isStrict) || !classScopes.empty();
    bool mustEager = isIife || isCtor || isDerivedCtor ||
                     !baseFieldsInitVar.empty() || !derivedFieldsInitVar.empty() ||
                     (fc && (fc->boxAllLocals || hasAnyWith() || importSeq != 0 ||
                             (fc->isGlobal && inBlockScope()))) ||
                     (lb->strictKeep && outerStrict);
    if (mustEager) {
      Parser lp(fnAst->srcBuf(), *lb, &rt, false);
      Ast* bodyBlk = lp.parseBodyTree(lb->concise);  // it knows "use strict"
      Ast syn = *fnAst;
      AstExtra ext = *fnAst->ext;
      syn.ext = &ext;
      syn.a = bodyBlk;
      lp.numberFunctions(&syn);
      return compileFuncBody(&syn, isCtor, baseFieldsInitVar, derivedFieldsInitVar, isDerivedCtor, isIife);
    }
    const std::string& ctxName = fnAst->str2();
    JSProto* p = newProto(!ctxName.empty() ? ctxName : (fnAst->str.empty() ? "<anon>" : fnAst->str.s()));
    if (ctxName.empty())
      p->nameOff = fnAst->str.empty() ? (u32)p->name.size() : (fnAst->ext ? fnAst->ext->nameOff : 0);
    p->sourceBuf = fnAst->srcBuf();
    p->sourceOff = fnAst->ext->srcOff;
    p->isHostScript = fnAst->ext->hostScript;
    if (p->isHostScript)
      p->callScope = JSRuntime::kAnyScope;
    p->sourceLen = fnAst->ext->srcLen;
    p->fileName = rt.currentParseFile;
    p->startLine = fnAst->startLine;
    p->startCol = fnAst->startCol;
    p->isArrow = fnAst->flag;
    p->isMethod = fnAst->flag2;
    p->isAsync = fnAst->isAsync;
    p->isGen = fnAst->isGen;
    bool hasDirective = lb->strict;
    p->isStrict = outerStrict || hasDirective;
    bool hasNonSimpleParams = false;
    u32 nfixed = 0;
    for (const auto& par : fnAst->params()) {
      hasNonSimpleParams |= par.isRest || par.pat || par.def;
      if (par.isRest) {
        p->hasRest = true;
        break;
      }
      nfixed++;
    }
    p->nparams = nfixed;
    p->length = lengthOf(fnAst);
    p->hasNonSimpleParams = hasNonSimpleParams;
    if (hasNonSimpleParams && hasDirective)
      rt.throwSyntaxError("Illegal 'use strict' directive in function with non-simple parameter list");
    if (p->isStrict && !p->isMethod && !isCtor)
      checkStrictName(fnAst->str);
    auto li = std::make_unique<LazyFuncInfo>();
    li->srcBuf = fnAst->srcBuf();
    li->body = *fnAst->ext->lazy;
    li->hasRest = p->hasRest;
    li->isStrict = p->isStrict;
    li->paramNames.reserve(fnAst->params().size());
    for (const auto& par : fnAst->params()) {
      if (p->isStrict)
        checkStrictName(par.name);
      if (!par.name.empty() && (p->isStrict || fnAst->flag || fnAst->flag2 || hasNonSimpleParams)) {
        for (u32 prev : li->paramNames)
          if (prev == par.name.n->id)
            rt.throwSyntaxError("Duplicate parameter name not allowed in this context");
      }
      li->paramNames.push_back(par.name.n->id);
    }
    // What it captures: its free names that are variables of the functions around it
    for (LazyBody::FreeName f : lb->freeNames) {
      const std::string& nm = lb->names->names[f.id].text;
      const int loc = fc && !fc->isGlobal ? findLocalIn(fc, nm) : -1, up = fc && !fc->isGlobal && loc < 0 ? resolveUpvalIn(fc, nm) : -1;
      if (loc < 0 && up < 0) {
        if (f.assigned)
          if (u32 gid = rt.internScopeGlobal(nm); gid < rt.globalMutInFn.size() && !rt.globalMutInFn[gid])
            rt.globalMutInFn[gid] = 1;
        continue;
      }
      const bool local = loc >= 0;
      const u32 at = (u32)(local ? loc : up), idx = (u32)p->upvalDescs.size();
      p->upvalDescs.push_back(UpvalDesc{local, at});
      const u8 isC = local ? fc->localIsConst[at] : at < fc->upvalIsConst.size() ? fc->upvalIsConst[at]
                                                                                 : (u8)0u;
      if (idx < 64 && neverChanges(isC))
        p->constUpvalMask |= (1ULL << idx);
      li->upvalNames.push_back(f.id);
      li->upvalIsConst.push_back(isC);
      li->upvalMayTdz.push_back(local ? fc->localIsLexical[at] && !fc->localInitDone[at] : at < fc->upvalMayTdz.size() && fc->upvalMayTdz[at]);
      if (!f.assigned)
        continue;
      UpvalDesc d = {local, at};
      for (FnCtx* c = fc;; c = c->parent) {
        if (d.inLocal) {
          if (d.idx < c->localReassigned.size())
            c->localReassigned[d.idx] = true;
          break;
        }
        if (!c->parent || d.idx >= c->proto->upvalDescs.size())
          break;
        d = c->proto->upvalDescs[d.idx];
      }
    }
    p->lazy = std::move(li);
    p->isLazy = true;
    return p;
  }

  const std::string& ctxName = fnAst->str2();
  JSProto* p = reuseProto ? reuseProto : newProto(!ctxName.empty() ? ctxName : (fnAst->str.empty() ? "<anon>" : fnAst->str.s()));
  if (!reuseProto) {
    if (ctxName.empty())
      p->nameOff = fnAst->str.empty() ? (u32)p->name.size() : (fnAst->ext ? fnAst->ext->nameOff : 0);
    p->isIife = isIife && !hasDirectEval(fnAst);
if (fnAst->srcBuf()) {
      p->sourceBuf = fnAst->srcBuf();
      p->sourceOff = fnAst->ext->srcOff;
      p->isHostScript = fnAst->ext->hostScript;
      if (p->isHostScript)
        p->callScope = JSRuntime::kAnyScope;
      p->sourceLen = fnAst->ext->srcLen;
    }
    p->fileName = rt.currentParseFile;
    p->startLine = fnAst->startLine;
    p->startCol = fnAst->startCol;
    p->isArrow = fnAst->flag;
    p->isMethod = fnAst->flag2 && !isCtor;
    p->isCtor = isCtor;
    p->isDerivedCtor = isDerivedCtor;
    p->isAsync = fnAst->isAsync;
    p->isGen = fnAst->isGen;
  }
  bool hasDirective = hasUseStrictDirective(fnAst->a);
  p->isStrict = (reuseProto && lazyInfo ? lazyInfo->isStrict : false) ||
                (fc && fc->proto && fc->proto->isStrict) || isCtor || !classScopes.empty() || hasDirective;
  bool hasNonSimpleParams = false;
  for (const auto& par : fnAst->params())
    if (par.isRest || par.pat || par.def)
      hasNonSimpleParams = true;
  p->hasNonSimpleParams = hasNonSimpleParams;
  if (hasNonSimpleParams && hasDirective)
    rt.throwSyntaxError("Illegal 'use strict' directive in function with non-simple parameter list");
  if (p->isStrict && !p->isMethod && !isCtor && !reuseProto)  // else done, and the name may be one of a property
    checkStrictName(fnAst->str);
  OnFrame<std::unordered_set<std::string>> seenParams(&rt);
  {
    auto addParamName = [&](const std::string& pnm) {
      if (pnm.empty())
        return;
      if (p->isStrict)
        checkStrictName(pnm);
      if (!seenParams.insert(pnm).second && (p->isStrict || fnAst->flag || fnAst->flag2 || hasNonSimpleParams))
        rt.throwSyntaxError("Duplicate parameter name not allowed in this context");
    };
    for (const auto& par : fnAst->params()) {
      if (par.def) {
        if (p->isGen && astHasOpKind(par.def, AstKind::Yield))
          rt.throwSyntaxError("Yield expression not allowed in formal parameter");
        if (p->isAsync && astHasOpKind(par.def, AstKind::Await))
          rt.throwSyntaxError("Await expression not allowed in formal parameter");
      }
      if (par.pat)
        forEachPatName(par.pat, addParamName);
      else
        addParamName(par.name);
    }
  }
  OnFrame<FnCtx> ctx(&rt);
  ctx.parent = reuseProto ? nullptr : fc;
  ctx.proto = p;
  ctx.isGlobal = false;
  ctx.isArrow = fnAst->flag;
  ctx.boxAllLocals = hasDirectEval(fnAst->a);
  ctx.derivedFieldsInitVar = derivedFieldsInitVar;
  ctx.scopes.emplace_back();
  if (lazyInfo) {
    for (size_t i = 0; i < lazyInfo->upvalNames.size(); i++)
      ctx.upvalMap[lazyInfo->body->names->names[lazyInfo->upvalNames[i]].text] = (u32)i;
    ctx.upvalIsConst = lazyInfo->upvalIsConst;
    ctx.upvalMayTdz = lazyInfo->upvalMayTdz;
  }
  for (const auto& par : fnAst->params())
    if (hasDirectEval(par.def))
      ctx.boxAllLocals = true;
  useNumbers(fnAst, ctx);

  FnCtx* saved = fc;
  fc = &ctx;
  if (std::exchange(nextIsModuleBody, false))
    moduleBody = &ctx;
  // Allocate parameter locals
  u32 nfixed = 0;
  for (const auto& par : fnAst->params()) {
    if (par.isRest) {
      p->hasRest = true;
      break;
    }
    nfixed++;
  }
  p->nparams = nfixed;
  p->length = lengthOf(fnAst);
  bool paramNamedArgs = false;
  for (const auto& par : fnAst->params())
    if (par.name == "arguments")
      paramNamedArgs = true;
  bool needArgs = !ctx.isArrow && !paramNamedArgs && (ctx.boxAllLocals || hasLexicalRef(fnAst->a, true, false));
  if (!ctx.isArrow && !needArgs && !paramNamedArgs) {
    for (const auto& par : fnAst->params())
      if (hasLexicalRef(par.def, true, false))
        needArgs = true;
  }
  bool mappedArgs = needArgs && !p->isStrict && !hasNonSimpleParams && nfixed > 0;
  OnFrame<std::vector<std::pair<u32, bool>>> paramSlots(&rt);
  for (size_t i = 0; i < fnAst->params().size(); i++) {
    bool cap = !fnAst->params()[i].pat &&
               (mappedArgs || ctx.boxAllLocals || ctx.captures(fnAst->params()[i].name));
    u32 s = allocLocal(fnAst->params()[i].pat ? "" : fnAst->params()[i].name.s(), cap);
    paramSlots.push_back({s, cap});
  }
  if (mappedArgs) {
    p->mappedArgSlots.assign(nfixed, UINT32_MAX);
    OnFrame<std::unordered_set<std::string>> lastSeen(&rt);
    for (int i = (int)nfixed - 1; i >= 0; i--) {
      const std::string& pnm = fnAst->params()[(size_t)i].name;
      if (!pnm.empty() && lastSeen.insert(pnm).second)
        p->mappedArgSlots[(size_t)i] = paramSlots[(size_t)i].first;
    }
  }
  // Box captured `this` if an inner arrow function references `this` (or allocate mutable `<this>` for derived constructors)
  if (!ctx.isArrow && (ctx.boxAllLocals || ctx.captures("<this>") || isDerivedCtor)) {
    const bool capThis = ctx.boxAllLocals || ctx.captures("<this>");
    const bool checked = isDerivedCtor && !callsSuperFirst(fnAst);
    auto store = [&](u32 slot, auto&& value) {
      if (capThis)
        emit(BcOp::AllocUpval, slot);
      value();
      emit(capThis ? BcOp::StoreCell : BcOp::StoreLocal, slot);
      emit(BcOp::Pop);
    };
    ctx.thisCellSlot = allocLocal("<this>", capThis, false, checked, !checked);
    if (checked) {
      store(allocLocal("<new.this>", capThis), [&] { emitPushThis(); });
      store(allocLocal("<super.called>", capThis), [&] { emitVal(JS_FALSE); });
    } else if (isDerivedCtor && !capThis) {
      p->derivedThisLocal = ctx.thisCellSlot;
    }
    store(ctx.thisCellSlot, [&] {
      if (checked)
        emitVal(JS_TDZ);
      else
        emitPushThis();
    });
  }
  // Lazily materialize `arguments` ONLY when statically referenced by this function or an inner arrow!
  u32 deferredArgsSlot = UINT32_MAX;
  bool deferredArgsCap = false;
  if (!ctx.isArrow) {
    if (needArgs) {
      p->hasArguments = true;
      bool capA = ctx.boxAllLocals || ctx.captures("arguments");
      u32 as = allocLocal("arguments", capA);
      if (mappedArgs) {
        deferredArgsSlot = as;
        deferredArgsCap = capA;
      } else if (capA) {
        u32 tmp = allocLocal();
        emit(BcOp::MakeArguments, tmp);
        emit(BcOp::AllocUpval, as);
        emit(BcOp::LoadLocal, tmp);
        emit(BcOp::StoreCell, as);
        emit(BcOp::Pop);
      } else {
        emit(BcOp::MakeArguments, as);
      }
    }
    bool needNT = ctx.boxAllLocals || hasLexicalRef(fnAst->a, false, true);
    bool userNT = ctx.boxAllLocals || hasLexicalRef(fnAst->a, false, true, true);
    if (!needNT || !userNT) {
      for (const auto& par : fnAst->params()) {
        if (hasLexicalRef(par.def, false, true))
          needNT = true;
        if (hasLexicalRef(par.def, false, true, true))
          userNT = true;
      }
    }
    if (needNT) {
      p->usesNewTarget = true;
      p->usesUserNewTarget = userNT;
      bool capNT = ctx.boxAllLocals || ctx.captures("<new.target>");
      u32 ns = allocLocal("<new.target>", capNT);
      if (capNT)
        emit(BcOp::AllocUpval, ns);
      emit(BcOp::GetNewTarget);
      emit(capNT ? BcOp::StoreCell : BcOp::StoreLocal, ns);
      emit(BcOp::Pop);
    }
  }
  // Names of the parameter list that a default uses before their turn are uninitialized until then: its closures need
  // the final cell, any other use has to throw. `held` is where the argument waits
  bool ownEval = hasOwnEval(fnAst->a);
  for (const auto& par : fnAst->params())
    ownEval |= hasOwnEval(par.def) || hasOwnEval(par.pat);
  if (!p->isStrict && ownEval) {
    const u32 ws = allocLocal("", true);
    emit(BcOp::AllocUpval, ws);
    emitVal(JS_TDZ);
    emit(BcOp::WithObj);
    emit(BcOp::StoreCell, ws);
    emit(BcOp::Pop);
    fc->withSlots.push_back(FnCtx::WithBinding{kEvalVars + std::to_string(rt.withSeq++), ws, 0});
    fc->ownEvalVars = true;
  }
  OnFrame<std::vector<u32>> held(&rt, fnAst->params().size(), UINT32_MAX);
  bool lateRest = false;
  if (hasNonSimpleParams) {
    OnFrame<std::unordered_set<std::string_view>> refs(&rt);
    bool eval = false;
    auto uninit = [&](u32 s, bool cap) {
      if (cap)
        emit(BcOp::AllocUpval, s);
      emitVal(JS_TDZ);
      emit(cap ? BcOp::StoreCell : BcOp::StoreLocal, s);
      emit(BcOp::Pop);
    };
    auto bindName = [&](const std::string& nm) {
      if ((eval || refs.count(nm)) && !ctx.scopes[0].count(nm)) {
        bool cap = shouldBox(nm);
        uninit(allocLocal(nm, cap, false, true, false), cap);
      }
    };
    for (size_t i = 0; i < held.size(); i++) {
      const auto& par = fnAst->params()[i];
      collectRefs(par.def, refs, true);
      eval |= hasDirectEval(par.def);
      lateRest |= !par.isRest && (par.def || par.pat);
      if (par.pat) {
        walkPatBinds(par.pat, refs, eval, bindName);
      } else if (eval || refs.count(par.name)) {
        u32 s = paramSlots[i].first;
        held[i] = allocLocal();
        emit(BcOp::LoadLocal, s);
        emit(BcOp::StoreLocal, held[i]);
        emit(BcOp::Pop);
        uninit(s, paramSlots[i].second);
        fc->localIsLexical[s] = true;
        fc->localInitDone[s] = false;
      }
    }
  }
  fc->inParams = hasNonSimpleParams;
  auto collectRest = [&] {
    u32 rs = paramSlots.back().first, tmp = held.back();
    bool rcap = paramSlots.back().second;
    if (rcap || tmp != UINT32_MAX) {
      const bool inPlace = tmp != UINT32_MAX;
      if (!inPlace)
        tmp = allocLocal();
      emit(BcOp::CollectRest, nfixed, tmp);
      if (!inPlace)
        emit(BcOp::AllocUpval, rs);
      emit(BcOp::LoadLocal, tmp);
      emit(rcap ? BcOp::StoreCell : BcOp::StoreLocal, rs);
      emit(BcOp::Pop);
      fc->localInitDone[rs] = true;
    } else
      emit(BcOp::CollectRest, nfixed, rs);
    if (fnAst->params().back().pat) {
      emit(BcOp::LoadLocal, rs);
      compilePatBind(fnAst->params().back().pat, true, T_LET);
    }
  };
  if (p->hasRest && !lateRest)
    collectRest();
  // Box captured fixed params, evaluate default values, and bind destructuring params
  for (u32 i = 0; i < nfixed; i++) {
    u32 s = paramSlots[i].first;
    bool cap = paramSlots[i].second;
    const bool early = held[i] != UINT32_MAX;
    if (fnAst->params()[i].def) {
      const u32 v = early ? held[i] : s;
      emit(BcOp::LoadLocal, v);
      emitVal(JS_UNDEF);
      emit(BcOp::BinOp, B_SEQ);
      u32 jf = emit(BcOp::JmpFalse);
      compileExpr(fnAst->params()[i].def);
      emit(BcOp::StoreLocal, v);
      emit(BcOp::Pop);
      patch(jf, curPc());
    }
    if (early) {
      emit(BcOp::LoadLocal, held[i]);
      emit(cap ? BcOp::StoreCell : BcOp::StoreLocal, s);
      emit(BcOp::Pop);
      fc->localInitDone[s] = true;
    } else if (fnAst->params()[i].pat) {
      emit(BcOp::LoadLocal, s);
      compilePatBind(fnAst->params()[i].pat, true, T_LET);
    } else if (cap) {
      u32 tmp = allocLocal();
      emit(BcOp::LoadLocal, s);
      emit(BcOp::StoreLocal, tmp);
      emit(BcOp::Pop);
      emit(BcOp::AllocUpval, s);
      emit(BcOp::LoadLocal, tmp);
      emit(BcOp::StoreCell, s);
      emit(BcOp::Pop);
    }
  }
  if (p->hasRest && lateRest)
    collectRest();
  fc->inParams = false;
  for (size_t i = 0; i < held.size(); i++)
    if (held[i] != UINT32_MAX)
      fc->localIsLexical[paramSlots[i].first] = false;
  if (deferredArgsSlot != UINT32_MAX) {
    if (deferredArgsCap) {
      u32 tmp = allocLocal();
      emit(BcOp::MakeArguments, tmp);
      emit(BcOp::AllocUpval, deferredArgsSlot);
      emit(BcOp::LoadLocal, tmp);
      emit(BcOp::StoreCell, deferredArgsSlot);
      emit(BcOp::Pop);
    } else {
      emit(BcOp::MakeArguments, deferredArgsSlot);
    }
  }
  if (p->isGen && hasNonSimpleParams) {  // errors up to here are those of the call
    p->bindsAtCall = true;
    emitVal(JS_UNDEF);
    emit(BcOp::Yield, 0, 1);
    emit(BcOp::Pop);
  }
  // Hoist all `var` declarations to function entry so captured vars inside branches always have valid cells!
  {
    OnFrame<std::vector<std::string>> hvars(&rt);
    // A variable with the name of a parameter is one of its own if closures of the parameter list use that parameter
    if (hasNonSimpleParams) {
      OnFrame<std::unordered_set<std::string_view>> refs(&rt);
      for (const auto& par : fnAst->params()) {
        collectRefs(par.def, refs, false);
        collectRefs(par.pat, refs, false);
      }
      if (!refs.empty())
        hoistVarDecls(fnAst->a, hvars, 0, true);
      for (const auto& vn : hvars)
        if (ctx.scopes[0].count(vn) && refs.erase(vn)) {
          emitLoadVar(resolveVar(vn));
          const bool cap = shouldBox(vn);
          const u32 slot = allocLocal("", cap);
          ctx.scopes[0][vn] = slot;
          if (cap)
            emit(BcOp::AllocUpval, slot);
          emit(cap ? BcOp::StoreCell : BcOp::StoreLocal, slot);
          emit(BcOp::Pop);
        }
      hvars.clear();
    }
    hoistVarDecls(fnAst->a, hvars);
    auto isParam = [&](const std::string& name) {
      bool found = false;
      for (const auto& par : fnAst->params())
        if (par.pat)
          forEachPatName(par.pat, [&](const std::string& nm) { found |= nm == name; });
        else
          found |= par.name == name;
      return found;
    };
    noteBlockFns(fnAst->a, isParam, [&](const std::string& nm) { hvars.push_back(nm); });
    for (const auto& vn : hvars) {
      if (ctx.scopes[0].count(vn) || isModuleName(vn, true))
        continue;
      bool cap = shouldBox(vn);
      u32 slot = fc->proto->nlocals++;
      fc->localCaptured.push_back(cap);
      fc->localIsConst.push_back(false);
      fc->localReassigned.push_back(false);
      fc->localIsLexical.push_back(false);
      fc->localInitDone.push_back(true);
      ctx.scopes[0][vn] = slot;
      if (cap)
        emit(BcOp::AllocUpval, slot);
    }
  }
  // Emit base-class instance fields & private methods before constructor body
  if (!baseFieldsInitVar.empty())
    emitCallFieldsInit(baseFieldsInitVar);
  // Compile body
  p->neverWaits = p->isAsync && !p->isGen && !hasNonSimpleParams && moduleBody != &ctx && !hasTopLevelAwait(fnAst->a);
  const bool isEmpty = fnAst->a && fnAst->a->kind == AstKind::Block && fnAst->a->list.empty();
  u32 ptAll = ~0u;
  if (p->neverWaits && !isEmpty) {
    p->hasTry = true;
    ptAll = emit(BcOp::PushTry);
    fc->tryDepth++;
  }
  if (fnAst->a && fnAst->a->kind == AstKind::Block) {
    if (!seenParams.empty())
      validateBlockEarlyErrors(fnAst->a, &seenParams);
    compileBlockBody(fnAst->a, false);
  } else if (fnAst->a)
    compileStmt(fnAst->a);
  if (ptAll != ~0u) {
    fc->tryDepth--;
    emit(BcOp::PopTry);
  }
  if (isDerivedCtor)
    emitLoadThis();
  else if (p->neverWaits)
    emitSettled(natAsyncReturned, [&] { emitVal(JS_UNDEF); });
  else
    emitVal(JS_UNDEF);
  emit(BcOp::Ret);
  if (ptAll != ~0u) {
    patch(ptAll, curPc());
    emitSettled(natAsyncThrew, [&] { emit(BcOp::GetThrown); });
    emit(BcOp::Ret);
  }
  // Detect functions where `arguments` is ONLY passed to `f.apply(thisArg, arguments)`
  // or read via `arguments.length` / `arguments[expr]` (zero-alloc virtual arguments!)
  if (p->hasArguments && !p->isAsync && !p->isGen && !p->hasTry) {
    const auto& bc = p->code;
    u32 maLoc = UINT32_MAX, maCnt = 0, useCnt = 0;
    bool ok = true, usedApply = false;
    OnFrame<std::vector<u32>> lenPcs(&rt);
    OnFrame<std::vector<u32>> elemPcs(&rt);
    OnFrame<std::vector<u8>> isJmpTgt(&rt, bc.size() + 1, 0);
    for (const BcInst& bi : bc) {
      if (bi.op == BcOp::Jmp || bi.op == BcOp::JmpFalse || bi.op == BcOp::JmpTrue || bi.op == BcOp::JmpNotNullish) {
        if (bi.imm < isJmpTgt.size())
          isJmpTgt[bi.imm] = 1;
      } else if (bi.op == BcOp::Switch) {
        for (u32 t : p->switches[bi.imm].uniqueTargets)
          if (t < isJmpTgt.size())
            isJmpTgt[t] = 1;
      } else if (bi.op == BcOp::DirectEval || bi.op == BcOp::WithObj || bi.op == BcOp::WithHas) {
        ok = false;
      } else if (bi.op == BcOp::MakeArguments) {
        maLoc = bi.imm;
        maCnt++;
      }
    }
    if (ok && maCnt == 1 && maLoc != UINT32_MAX) {
      u32 aliasLoc = UINT32_MAX, aliasInitPc = UINT32_MAX;
      for (size_t k = 0; k < bc.size(); k++) {
        if (k > 0 && isJmpTgt[k])
          break;
        BcOp op = bc[k].op;
        if (op == BcOp::Jmp || op == BcOp::JmpFalse || op == BcOp::JmpTrue || op == BcOp::JmpNotNullish ||
            op == BcOp::Switch || op == BcOp::Ret || op == BcOp::Throw)
          break;
        if (op == BcOp::LoadLocal && bc[k].imm == maLoc && k + 2 < bc.size() && !isJmpTgt[k + 1] &&
            !isJmpTgt[k + 2] && bc[k + 1].op == BcOp::StoreLocal && bc[k + 1].imm != maLoc &&
            bc[k + 2].op == BcOp::Pop) {
          aliasLoc = bc[k + 1].imm;
          aliasInitPc = (u32)k;
          break;
        }
      }
      auto isArgsLoc = [&](u32 loc) { return loc == maLoc || (aliasLoc != UINT32_MAX && loc == aliasLoc); };
      for (size_t k = 0; k < bc.size(); k++) {
        const BcInst& bi = bc[k];
        if ((bi.op == BcOp::StoreLocal || bi.op == BcOp::AllocUpval || bi.op == BcOp::LoadCell ||
             bi.op == BcOp::StoreCell) &&
            bi.imm == maLoc) {
          ok = false;
          break;
        }
        if (aliasLoc != UINT32_MAX && bi.imm == aliasLoc &&
            (bi.op == BcOp::AllocUpval || bi.op == BcOp::LoadCell || bi.op == BcOp::StoreCell ||
             (bi.op == BcOp::StoreLocal && k != aliasInitPc + 1) || (bi.op == BcOp::LoadLocal && k < aliasInitPc))) {
          ok = false;
          break;
        }
        if (bi.op == BcOp::LoadLocal && isArgsLoc(bi.imm)) {
          if (bi.imm == maLoc && k == aliasInitPc)
            continue;
          if (bi.imm == maLoc && p->mappedArgSlots.empty() && k + 1 < bc.size() && bc[k + 1].op == BcOp::CallMethod &&
              bc[k + 1].aux == 2 && !isJmpTgt[k + 1]) {
            usedApply = true;
            useCnt++;
          } else if (k + 1 < bc.size() && !isJmpTgt[k + 1] && bc[k + 1].op == BcOp::GetProp &&
                     p->propICs[bc[k + 1].imm].propId == rt.propLength) {
            lenPcs.push_back((u32)(k + 1));
            useCnt++;
          } else {
            // Match `arguments[expr]` for simple pure index expressions
            int d = 0;
            bool matched = false;
            for (size_t j = k + 1; j < bc.size() && j <= k + 12 && !isJmpTgt[j]; j++) {
              const BcInst& bj = bc[j];
              if (d == 1 && bj.op == BcOp::GetElem) {
                elemPcs.push_back((u32)j);
                useCnt++;
                matched = true;
                break;
              }
              if (bj.op == BcOp::LoadLocal && isArgsLoc(bj.imm) && j + 1 < bc.size() && !isJmpTgt[j + 1] &&
                  bc[j + 1].op == BcOp::GetProp && p->propICs[bc[j + 1].imm].propId == rt.propLength) {
                d++;
                j++;
              } else if (bj.op == BcOp::PushNum || bj.op == BcOp::PushVal || bj.op == BcOp::LoadUpval ||
                         bj.op == BcOp::LoadGlobal ||
                         ((bj.op == BcOp::LoadLocal || bj.op == BcOp::LoadCell) && !isArgsLoc(bj.imm))) {
                d++;
              } else if (bj.op == BcOp::BinOp && bj.imm <= B_USHR && d >= 2) {
                d--;
              } else if (bj.op == BcOp::UnOp && bj.imm != U_TYPEOF && d >= 1) {
                // delta 0
              } else if (bj.op == BcOp::GetProp && p->propICs[bj.imm].propId == rt.propLength && d >= 1) {
                // delta 0
              } else {
                break;
              }
            }
            if (!matched) {
              ok = false;
              break;
            }
          }
        }
      }
      if (ok && useCnt > 0) {
        p->elideArgsLocal = maLoc;
        for (u32 lp : lenPcs) {
          p->code[lp].op = BcOp::ArgsLen;
          p->code[lp].imm = 0;
          p->code[lp].aux = 0;
        }
        for (u32 ep : elemPcs) {
          p->code[ep].op = BcOp::ArgsElem;
          p->code[ep].imm = 0;
          p->code[ep].aux = 0;
        }
        // Detect `function() { this.<prop>.apply(this, arguments); }` (Prototype.js Class.create pattern)
        if (aliasLoc == UINT32_MAX && usedApply && lenPcs.empty() && elemPcs.empty() &&
            p->nparams == 0 && bc.size() == 11 && bc[0].op == BcOp::MakeArguments && bc[0].imm == maLoc &&
            (bc[1].op == BcOp::PushThis || bc[1].op == BcOp::LoadUpval) && bc[2].op == BcOp::GetProp && bc[3].op == BcOp::Dup &&
            bc[4].op == BcOp::GetProp && p->propICs[bc[4].imm].propId == rt.propApply &&
            bc[5].op == BcOp::PushThis && bc[6].op == BcOp::LoadLocal && bc[6].imm == maLoc &&
            bc[7].op == BcOp::CallMethod && bc[7].aux == 2 && bc[8].op == BcOp::Pop &&
            bc[9].op == BcOp::PushVal && p->vals[bc[9].imm] == JS_UNDEF && bc[10].op == BcOp::Ret) {
          p->forwardCtorPropId = p->propICs[bc[2].imm].propId;
          if (bc[1].op == BcOp::LoadUpval) {
            p->forwardCtorSelfUv = bc[1].imm;
            p->forwardCtorStatic = true;
          }
        } else if (aliasLoc == UINT32_MAX && usedApply && lenPcs.empty() && elemPcs.empty() &&
                   p->nparams == 0 && bc.size() == 26 && bc[0].op == BcOp::MakeArguments && bc[0].imm == maLoc &&
                   bc[1].op == BcOp::LoadUpval && bc[2].op == BcOp::GetProp && bc[3].op == BcOp::Dup &&
                   bc[4].op == BcOp::GetProp && p->propICs[bc[4].imm].propId == rt.propApply &&
                   bc[5].op == BcOp::PushThis && bc[6].op == BcOp::LoadLocal && bc[6].imm == maLoc &&
                   bc[7].op == BcOp::CallMethod && bc[7].aux == 2 && bc[8].op == BcOp::Pop &&
                   bc[9].op == BcOp::PushThis && bc[10].op == BcOp::GetProp &&
                   p->propICs[bc[10].imm].propId == rt.propConstructor &&
                   bc[11].op == BcOp::LoadUpval && bc[11].imm == bc[1].imm &&
                   bc[12].op == BcOp::BinOp && bc[12].imm == B_SEQ &&
                   bc[13].op == BcOp::Dup && bc[14].op == BcOp::JmpFalse && bc[14].imm == 23 &&
                   bc[15].op == BcOp::Pop && bc[16].op == BcOp::PushThis && bc[17].op == BcOp::GetProp &&
                   p->propICs[bc[17].imm].propId == p->propICs[bc[2].imm].propId &&
                   bc[18].op == BcOp::Dup && bc[19].op == BcOp::GetProp &&
                   p->propICs[bc[19].imm].propId == rt.propApply &&
                   bc[20].op == BcOp::PushThis && bc[21].op == BcOp::LoadLocal && bc[21].imm == maLoc &&
                   bc[22].op == BcOp::CallMethod && bc[22].aux == 2 && bc[23].op == BcOp::Pop &&
                   bc[24].op == BcOp::PushVal && p->vals[bc[24].imm] == JS_UNDEF && bc[25].op == BcOp::Ret) {
          p->forwardCtorPropId = p->propICs[bc[2].imm].propId;
          p->forwardCtorSelfUv = bc[1].imm;
        }
      }
    }
  }
  // Mark upvalues of nested closures whose owning cell in `ctx` was never reassigned (e.g. ES6 class/function bindings!)
  if (p->evalSites.empty()) {
    bool isOnceOwner = (p->id == 0 || p->isIife);
    OnFrame<std::vector<u32>> cellStores(&rt, ctx.localReassigned.size(), 0);
    for (const BcInst& bi : p->code)
      if (bi.op == BcOp::StoreCell && bi.imm < cellStores.size())
        cellStores[bi.imm]++;
    OnFrame<std::vector<bool>> immLoc(&rt, ctx.localReassigned.size(), false);
    for (size_t li = 0; li < immLoc.size(); li++)
      immLoc[li] = !ctx.localReassigned[li] && (li >= p->nparams || p->isIife) &&
                   (ctx.localIsLexical[li] || cellStores[li] <= 1);
    for (JSProto* sub : p->subProtos)
      if (sub && sub->evalSites.empty())
        markConstUpvals(sub, immLoc, true, isOnceOwner);
  }
  for (size_t i = 0; i + 1 < p->code.size(); i++)
    if (p->code[i].op == BcOp::Closure &&
        (p->code[i + 1].op == BcOp::CallMethod || p->code[i + 1].op == BcOp::CallVal)) {
      p->hasHoClosure = true;
      break;
    }
  fc = saved;
  finish(p);
  return p;
}

void Compiler::compileFuncExpr(const Ast* fnAst, bool isCtor,
                     const std::string& baseFieldsInitVar,
                     const std::string& derivedFieldsInitVar,
                     bool isDerivedCtor, bool bindSelfName, bool isIife) {
  rt.checkStack();
  if (!isIife && fc && fc->isGlobal && !fc->parent && fc->evalResSlot != UINT32_MAX && fc->prog &&
      fc->prog->list.size() == 1 && !fnAst->flag && fnAst->params().size() == 6 &&
      fnAst->params()[0].name == "exports" && fnAst->params()[1].name == "require" &&
      fnAst->params()[2].name == "module" && fnAst->params()[5].name == "__import_meta")
    isIife = true;
  u32 selfNameSlot = UINT32_MAX;
  if (bindSelfName && !fnAst->flag && !fnAst->str.empty()) {
    pushScope(fnAst);
    selfNameSlot = allocLocal(fnAst->str, true, true, true, false);
    fc->localIsConst[selfNameSlot] = 2u;
    fc->localInitDone[selfNameSlot] = true;
  }
  JSProto* sub = compileFuncBody(fnAst, isCtor, baseFieldsInitVar, derivedFieldsInitVar, isDerivedCtor, isIife);
  bool needSelfCell = false;
  if (selfNameSlot != UINT32_MAX) {
    if (!sub->evalSites.empty() || hasDirectEval(fnAst)) {
      needSelfCell = true;
    } else {
      for (const auto& uv : sub->upvalDescs)
        if (uv.inLocal && uv.idx == selfNameSlot) {
          needSelfCell = true;
          break;
        }
    }
    if (needSelfCell)
      emit(BcOp::AllocUpval, selfNameSlot);
  }
  u32 idx = (u32)fc->proto->subProtos.size();
  fc->proto->subProtos.push_back(sub);
  emit(BcOp::Closure, idx);
  if (selfNameSlot != UINT32_MAX) {
    if (needSelfCell) {
      emit(BcOp::StoreCell, selfNameSlot);
    } else if (selfNameSlot + 1 == fc->proto->nlocals) {
      fc->proto->nlocals--;
      fc->localCaptured.pop_back();
      fc->localIsConst.pop_back();
      fc->localReassigned.pop_back();
      fc->localIsLexical.pop_back();
      fc->localInitDone.pop_back();
    }
    fc->scopes.pop_back();
  }
}

// Leaves the object with the private methods and accessors of a class on the stack, which ends with constructor and prototype
void Compiler::emitPrivMethods(const Ast* cl, bool isStatic) {
  OnFrame<std::vector<u32>> pids(&rt);
  for (const auto& m : cl->methods()) {
    if (!m.isPrivate || m.elemKind != 0 || m.isStatic != isStatic)
      continue;
    const PrivName& n = classScopes.back().privPids[m.name];
    pids.push_back(m.accKind == 2 ? n.setter : n.pid);
    compileFuncExpr(m.fn);
    emit(BcOp::SetHomeObj, (u32)pids.size() + (isStatic ? 2u : 1u));
  }
  fc->proto->objLits.push_back(std::move(pids));
  emit(BcOp::NewObj, (u32)fc->proto->objLits.size() - 1);
}

void Compiler::emitClassCall(const Ast* cl, bool gen, bool async) {
  OnFrame<Ast> fn(&rt), blk(&rt), ret(&rt);
  OnFrame<AstExtra> ext(&rt);
  ret.kind = AstKind::Return;
  ret.a = const_cast<Ast*>(cl);
  blk.kind = AstKind::Block;
  blk.list.add(mem, &ret);
  fn.kind = AstKind::Func;
  fn.flag = true;
  fn.isGen = gen;
  fn.isAsync = async;
  fn.a = &blk;
  fn.startLine = cl->startLine;
  fn.startCol = cl->startCol;
  fn.ext = &ext;
  ext.src = cl->ext->src;
  ext.srcOff = cl->ext->srcOff;
  ext.srcLen = cl->ext->srcLen;
  ext.hostScript = cl->ext->hostScript;
  classInside = cl;
  emitNative(natEvalClass);
  compileFuncExpr(&fn);
  emit(BcOp::CallVal, addCallIC(), 1);
}

void Compiler::compileOftenClass(const Ast* cl) {
  const auto suspends = [&](bool yield) {
    return findTopLevelAwait(cl->a, yield) || std::any_of(cl->methods().begin(), cl->methods().end(), [&](const MethodDef& m) { return findTopLevelAwait(m.keyExpr, yield); });
  };
  const bool gen = fc->proto->isGen && suspends(true), async = suspends(false);
  if (!gen && !async)
    return emitClassCall(cl, false, false);
  OnFrame<Ast> wait(&rt), call(&rt);
  call.kind = AstKind::Class;
  call.a = const_cast<Ast*>(cl);
  wait.kind = gen ? AstKind::Yield : AstKind::Await;
  wait.flag = gen;
  wait.a = &call;
  classCall = &call;
  callGen = gen;
  compileExpr(&wait);
}

void Compiler::bindClass(const Ast* cl, bool atGlobal) {
  if (atGlobal) {
    emitStoreDeclGlobal(rt.internScopeGlobal(cl->str), STORE_INIT);
  } else if (!fc->scopes.empty() && fc->scopes.back().count(cl->str)) {
    u32 s = fc->scopes.back()[cl->str];
    emit(fc->localCaptured[s] ? BcOp::StoreCell : BcOp::StoreLocal, s);
    fc->localInitDone[s] = true;
  } else {
    bool cap = shouldBox(cl->str);
    u32 s = allocLocal(cl->str, cap);
    if (cap) {
      u32 tmp = allocLocal();
      emit(BcOp::StoreLocal, tmp);
      emit(BcOp::Pop);
      emit(BcOp::AllocUpval, s);
      emit(BcOp::LoadLocal, tmp);
      emit(BcOp::StoreCell, s);
    } else
      emit(BcOp::StoreLocal, s);
  }
}

[[gnu::noinline, gnu::cold]] void Compiler::compileClass(const Ast* cl, bool asExpr) {
  rt.checkStack();
  if (classCall == cl) {
    classCall = nullptr;
    return emitClassCall(cl->a, callGen, !callGen || fc->proto->isAsync);
  }
  if (!asExpr && isModuleName(cl->str, false)) {
    compileClass(cl, true);
    emitSetModuleName(cl->str);
    return;
  }
  const bool inside = std::exchange(classInside, nullptr) == cl;
  if (!inside && evaluatedOften(cl)) {
    compileOftenClass(cl);
    if (!asExpr && !cl->str.empty()) {
      bindClass(cl, atGlobalScope());
      emit(BcOp::Pop);
    }
    return;
  }
  if (!asExpr && !inside && namesItself(cl)) {
    compileClass(cl, true);
    bindClass(cl, atGlobalScope());
    emit(BcOp::Pop);
    return;
  }
  asExpr |= inside;
  // Set up lexical private-member scope for this class
  ClassScope cscope;
  const std::string& clName = cl->str.empty() ? cl->str2() : cl->str;
  const OnFrame<std::string> cPrefix(&rt, clName.empty() ? "<class>" : clName);
  u32 privBrand[2] = {0, 0};  // of instances and of the constructor
  const u32 firstPid = (u32)rt.propNames.size();
  for (const auto& m : cl->methods())
    if (m.isPrivate && !cscope.privPids.count(m.name)) {
      PrivName n;
      const OnFrame<std::string> nm(&rt, cPrefix + "." + m.name.s());
      if (m.elemKind == 0) {
        u32& brand = privBrand[m.isStatic];
        if (!brand)
          brand = rt.newPrivateId(clName.empty() ? "anonymous" : clName, m.isStatic ? JSRuntime::PRIV_STATIC_BRAND : JSRuntime::PRIV_BRAND);
        n.brand = brand;
        n.kind = m.accKind ? PrivName::Accessor : PrivName::Method;
        n.pid = rt.newPrivateId(nm, m.accKind ? JSRuntime::PRIV_GETTER : JSRuntime::PRIV_METHOD);
        n.setter = rt.newPrivateId(nm, m.accKind ? JSRuntime::PRIV_SETTER : JSRuntime::PRIV_CONST);
      } else {
        n.pid = rt.newPrivateId(nm, JSRuntime::PRIV_FIELD);
      }
      cscope.privPids[m.name] = n;
    }
  if (inside) {
    fc->proto->isClassEval = true;
    fc->proto->privBase = firstPid;
    fc->proto->privCount = (u32)rt.propNames.size() - firstPid;
  }
  classScopes.push_back(std::move(cscope));
  const bool atGlobal = atGlobalScope();
  const size_t outerScopes = fc->scopes.size();
  u32 exprNameSlot = UINT32_MAX;
  if (asExpr && !cl->str.empty()) {
    pushScope(cl);
    exprNameSlot = allocLocal(cl->str, true, true, true, false);
    emit(BcOp::AllocUpval, exprNameSlot);
    emitVal(JS_TDZ);
    emit(BcOp::StoreCell, exprNameSlot);
    emit(BcOp::Pop);
  }

  // The computed keys of fields are evaluated in their place among the elements, and kept: in a cell for the instances
  OnFrame<std::vector<FieldInit>> instFields(&rt);
  OnFrame<std::unordered_map<const MethodDef*, u32>> keySlots(&rt);
  for (const auto& m : cl->methods()) {
    if (m.elemKind != 1)
      continue;
    if (m.isStatic) {
      if (m.keyExpr)
        keySlots[&m] = allocLocal();
      continue;
    }
    FieldInit fi;
    fi.def = &m;
    if (m.keyExpr) {
      fi.computedKeyVar = "__ck$" + std::to_string(++computedKeySeq);
      emitVal(JS_UNDEF);
      keySlots[&m] = emitBindClassCell(cl, fi.computedKeyVar);
    }
    instFields.push_back(std::move(fi));
  }

  OnFrame<std::string> privMethodsVar(&rt);
  u32 privMethodsSlot = UINT32_MAX;
  if (privBrand[0]) {
    privMethodsVar = "__pm$" + std::to_string(++computedKeySeq);
    emitVal(JS_UNDEF);
    privMethodsSlot = emitBindClassCell(cl, privMethodsVar);
  }

  // Compile instance field/private-method initializer closure in the class scope
  OnFrame<std::string> fieldsInitVar(&rt);
  if (!instFields.empty() || privBrand[0]) {
    fieldsInitVar = "__fi$" + std::to_string(++computedKeySeq);
    compileInstanceFieldsClosure(instFields, cPrefix, privMethodsVar, privBrand[0]);
    emitBindClassCell(cl, fieldsInitVar);
  }

  const Ast* ctorAst = nullptr;
  for (const auto& m : cl->methods())
    if (m.isCtor())
      ctorAst = m.fn;
  const OnFrame<std::string> baseF(&rt, (!cl->a && !fieldsInitVar.empty()) ? fieldsInitVar : std::string{});
  const OnFrame<std::string> derF(&rt, (cl->a && !fieldsInitVar.empty()) ? fieldsInitVar : std::string{});
  OnFrame<Ast> synthCtor(&rt);
  OnFrame<AstExtra> synthCtorExt(&rt);
  OnFrame<Ast> synthBlk(&rt);
  if (!ctorAst) {
    synthCtor.kind = AstKind::Func;
    synthCtor.str = text(clName.empty() ? "<ctor>" : clName);
    synthCtor.ext = &synthCtorExt;
    synthCtorExt.nameOff = clName.empty() ? (u32)synthCtor.str.size() : 0;
    synthBlk.kind = AstKind::Block;
    if (cl->a) {
      // Synthetic super(...args)
      synthCtorExt.params.add(mem, Param{text("__args"), nullptr, nullptr, true});
      OnFrame<Ast> sup(&rt), call(&rt), sp(&rt), id(&rt), es(&rt);
      sup.kind = AstKind::Super;
      id.kind = AstKind::Ident;
      id.str = text("__args");
      sp.kind = AstKind::Spread;
      sp.flag = true;  // the array itself: ECMA-262 15.7.14 uses no iterator here
      sp.a = &id;
      call.kind = AstKind::Call;
      call.a = &sup;
      call.list.add(mem, &sp);
      es.kind = AstKind::Return;
      es.a = &call;
      synthBlk.list.add(mem, &es);
      synthCtor.a = &synthBlk;
      compileFuncExpr(&synthCtor, true, {}, derF, true);
      JSProto* const made = fc->proto->subProtos.back();
      made->isDefaultDerivedCtor = derF.empty();
      // The same with parameters instead of the list, see takePlainCtor()
      OnFrame<Ast> ctor2(&rt), blk2(&rt), es2(&rt), call2(&rt);
      OnFrame<AstExtra> ext2(&rt);
      constexpr u32 kPlainArgs = 6;
      call2.kind = AstKind::Call;
      call2.a = &sup;
      for (u32 i = 0; i < kPlainArgs; i++) {
        const AstStr name = text("__arg" + std::to_string(i));
        ext2.params.add(mem, Param{name, nullptr, nullptr, false});
        Ast* a = mem.make<Ast>();
        a->kind = AstKind::Ident;
        a->str = name;
        call2.list.add(mem, a);
      }
      es2.kind = AstKind::ExprStmt;
      es2.a = &call2;
      blk2.kind = AstKind::Block;
      blk2.list.add(mem, &es2);
      ctor2.kind = synthCtor.kind;
      ctor2.str = synthCtor.str;
      ctor2.ext = &ext2;
      ext2.nameOff = synthCtorExt.nameOff;
      ctor2.a = &blk2;
      JSProto* const plain = compileFuncBody(&ctor2, true, {}, derF, true);
      const auto same = [](const UpvalDesc& x, const UpvalDesc& y) { return x.inLocal == y.inLocal && x.idx == y.idx; };
      if (std::equal(plain->upvalDescs.begin(), plain->upvalDescs.end(), made->upvalDescs.begin(), made->upvalDescs.end(), same)) {
        plain->isDefaultDerivedCtor = made->isDefaultDerivedCtor;
        plain->length = made->length;
        plain->plainOf = made;
        made->plainCtor = plain;
      }
    } else {
      synthCtor.a = &synthBlk;
      compileFuncExpr(&synthCtor, true, baseF, {}, false);
    }
  } else
    compileFuncExpr(ctorAst, true, baseF, derF, cl->a != nullptr);
  if (cl->srcBuf() && !fc->proto->subProtos.empty()) {
    for (JSProto* p = fc->proto->subProtos.back(); p; p = p->plainCtor) {
      p->sourceBuf = cl->srcBuf();
      p->sourceOff = cl->ext->srcOff;
      p->isHostScript = cl->ext->hostScript;
      if (p->isHostScript)
        p->callScope = JSRuntime::kAnyScope;
      p->sourceLen = cl->ext->srcLen;
    }
  }
  // Stack: [ctor]
  if (const auto it = classKeys.find(cl); it != classKeys.end()) {  // static members can ask for it
    if (it->second.var.empty())
      emit(BcOp::LoadLocal, it->second.local);
    else
      emitLoadVar(resolveVar(it->second.var));
    emitVal(JS_UNDEF);
    emit(BcOp::DefAccessorDyn, DEF_NAMES_OBJ);
    classKeys.erase(it);
  }
  emit(BcOp::Dup);
  if (cl->a) {  // without the private names of the class
    auto own = std::exchange(classScopes.back().privPids, {});
    compileExpr(cl->a);
    classScopes.back().privPids = std::move(own);
  } else
    emitVal(JS_HOLE);
  emit(BcOp::SetClassProto);  // Stack: [ctor, protoObj]
  if (!fieldsInitVar.empty()) {
    // Bind [[HomeObject]] of instance-fields initializer to protoObj so `super.prop` works
    emitLoadVar(resolveVar(fieldsInitVar));  // [ctor, protoObj, initFn]
    emit(BcOp::SetHomeObj, 2);
    emit(BcOp::Pop);  // [ctor, protoObj]
  }
  if (privBrand[0]) {
    emitPrivMethods(cl, false);
    emit(BcOp::StoreCell, privMethodsSlot);
    emit(BcOp::Pop);
  }
  if (privBrand[1]) {
    emitPrivMethods(cl, true);
    const u32 methods = allocLocal(), proto = allocLocal();
    emit(BcOp::StoreLocal, methods);
    emit(BcOp::Pop);
    emit(BcOp::StoreLocal, proto);
    emit(BcOp::Pop);
    emit(BcOp::Dup);
    emit(BcOp::LoadLocal, methods);
    emit(BcOp::SetProp, addPropIC(privBrand[1], PRIV_DEFINE));
    emit(BcOp::Pop);
    emit(BcOp::LoadLocal, proto);
  }
  // Attach prototype & static methods/accessors
  for (const auto& m : cl->methods()) {
    if (m.elemKind == 1 && m.keyExpr) {
      emitPropKey(m.keyExpr);
      emit(m.isStatic ? BcOp::StoreLocal : BcOp::StoreCell, keySlots[&m]);
      emit(BcOp::Pop);
    }
    if (m.elemKind != 0 || m.isPrivate)
      continue;
    if (!m.isStatic && !m.keyExpr && m.name == "constructor")
      continue;
    if (m.isStatic) {
      u32 tmpP = allocLocal();
      emit(BcOp::StoreLocal, tmpP);
      emit(BcOp::Pop);  // [ctor]
      emit(BcOp::Dup);
      if (m.keyExpr) {
        compileExpr(m.keyExpr);
        compileFuncExpr(m.fn);
        emit(BcOp::SetHomeObj, 3);
        if (m.accKind != 0)
          emit(BcOp::DefAccessorDyn, (m.accKind == 2 ? 5u : 4u) | DEF_NAMES);
        else
          emit(BcOp::DefAccessorDyn, 2u | DEF_NAMES);
      } else {
        compileFuncExpr(m.fn);
        emit(BcOp::SetHomeObj, 2);
        if (m.accKind != 0)
          emit(BcOp::DefAccessor, rt.internProp(m.name), (m.accKind == 2 ? 1u : 0u) | (cl->flag2 ? 0u : 4u));
        else
          emit(BcOp::DefAccessor, rt.internProp(m.name), cl->flag2 ? 3u : 2u);
      }
      emit(BcOp::Pop);
      emit(BcOp::LoadLocal, tmpP);
    } else {
      emit(BcOp::Dup);
      if (m.keyExpr) {
        compileExpr(m.keyExpr);
        compileFuncExpr(m.fn);
        emit(BcOp::SetHomeObj, 3);
        if (m.accKind != 0)
          emit(BcOp::DefAccessorDyn, (m.accKind == 2 ? 5u : 4u) | DEF_NAMES);
        else
          emit(BcOp::DefAccessorDyn, 2u | DEF_NAMES);
      } else {
        compileFuncExpr(m.fn);
        emit(BcOp::SetHomeObj, 2);
        if (m.accKind != 0)
          emit(BcOp::DefAccessor, rt.internProp(m.name), (m.accKind == 2 ? 1u : 0u) | (cl->flag2 ? 0u : 4u));
        else
          emit(BcOp::DefAccessor, rt.internProp(m.name), cl->flag2 ? 3u : 2u);
      }
      emit(BcOp::Pop);
    }
  }
  emit(BcOp::Pop);  // pop protoObj, leaving [ctor]

  // Bind class name before static fields/blocks so `static { C.x = ... }` sees `C`!
  if (exprNameSlot != UINT32_MAX) {
    emit(BcOp::StoreCell, exprNameSlot);
    fc->localInitDone[exprNameSlot] = true;
  } else if (!asExpr && !cl->str.empty()) {
    bindClass(cl, atGlobal);
  }

  // Execute static fields and static initialization blocks in declaration order (with `this === ctor`)
  for (const auto& m : cl->methods()) {
    if (!m.isStatic)
      continue;
    if (m.elemKind == 2) {
      // static { ... } block
      OnFrame<Ast> blkFn(&rt);
      blkFn.kind = AstKind::Func;
      blkFn.str = text(cPrefix + ".<static>");
      blkFn.a = m.fn;
      emit(BcOp::Dup);
      compileFuncExpr(&blkFn);
      emit(BcOp::SetHomeObj, 2);
      emit(BcOp::CallMethod, addCallIC(), 0);
      emit(BcOp::Pop);
    } else if (m.elemKind == 1) {
      // static field (public, private, or computed)
      emit(BcOp::Dup);  // [ctor, ctor]
      if (m.keyExpr)
        emit(BcOp::LoadLocal, keySlots[&m]);
      if (m.fn) {
        OnFrame<Ast> initFn(&rt), retSt(&rt), blk(&rt);
        retSt.kind = AstKind::Return;
        retSt.a = m.fn;
        blk.kind = AstKind::Block;
        blk.list.add(mem, &retSt);
        initFn.kind = AstKind::Func;
        initFn.str = text(cPrefix + ".<sinit>");
        initFn.a = &blk;
        // Push receiver `ctor` for initFn call
        if (m.keyExpr && isAnon(m.fn, AstKind::Class)) {
          const OnFrame<std::string> key(&rt, "__ck$" + std::to_string(++computedKeySeq));
          emitBindClassCell(cl, key);  // [ctor, ctor]
          classKeys[m.fn].var = key;
          emit(BcOp::Dup);  // [ctor, ctor, ctor]
          compileFuncExpr(&initFn);
          emit(BcOp::SetHomeObj, 2);
          emit(BcOp::CallMethod, addCallIC(), 0);  // [ctor, ctor, val]
          emitLoadVar(resolveVar(key));
          emit(BcOp::Swap);  // [ctor, ctor, key, val]
        } else if (m.keyExpr) {
          u32 kTmp = allocLocal();
          emit(BcOp::StoreLocal, kTmp);
          emit(BcOp::Pop);  // [ctor, ctor]
          emit(BcOp::Dup);  // [ctor, ctor, ctor]
          compileFuncExpr(&initFn);
          emit(BcOp::SetHomeObj, 2);
          emit(BcOp::CallMethod, addCallIC(), 0);  // [ctor, ctor, val]
          emit(BcOp::LoadLocal, kTmp);             // [ctor, ctor, val, key]
          emit(BcOp::Swap);                        // [ctor, ctor, key, val]
        } else {
          emit(BcOp::Dup);  // [ctor, ctor, ctor]
          compileFuncExpr(&initFn);
          emit(BcOp::SetHomeObj, 2);
          emit(BcOp::CallMethod, addCallIC(), 0);  // [ctor, ctor, val]
        }
      } else {
        emitVal(JS_UNDEF);
      }
      if (m.isPrivate)
        emit(BcOp::SetProp, addPropIC(classScopes.back().privPids[m.name].pid, PRIV_DEFINE));
      else if (m.keyExpr)
        emit(BcOp::DefAccessorDyn, 3u | namesFunc(m.fn));
      else
        emit(BcOp::DefAccessor, rt.internProp(m.name), 3u);
      emit(BcOp::Pop);
    }
  }

  fc->scopes.resize(outerScopes);
  classScopes.pop_back();
  if (!asExpr && !cl->str.empty())
    emit(BcOp::Pop);
}

// Calls `return` of an async iterator and waits for it. After an error in the loop its own errors do not count
void Compiler::emitAsyncClose(u32 iterS, bool afterError) {
  u32 pt = ~0u;
  if (afterError) {
    pt = emit(BcOp::PushTry);
    fc->tryDepth++;
  }
  const u32 retS = allocLocal();
  emit(BcOp::LoadLocal, iterS);
  emit(BcOp::GetProp, addPropIC(rt.propReturn));
  emit(BcOp::StoreLocal, retS);
  const u32 jHas = emit(BcOp::JmpNotNullish);
  const u32 jNone = emit(BcOp::Jmp);
  patch(jHas, curPc());
  emit(BcOp::LoadLocal, iterS);
  emit(BcOp::LoadLocal, retS);
  emit(BcOp::CallMethod, addCallIC(), 0);
  emit(BcOp::Await);
  if (afterError)
    emit(BcOp::Pop);
  else
    emit(BcOp::IterTrack, kIterCheckResult);
  patch(jNone, curPc());
  if (afterError) {
    fc->tryDepth--;
    emit(BcOp::PopTry);
    patch(pt, curPc());
  }
}

// In yield*, return() and throw() go to the inner iterator. Stack: value, whether it is return()
void Compiler::emitDelegate(u32 itS, u32 sentS, u32 stepS, u32 gotStep, u32 pass, bool isAG) {
  const u32 methodS = allocLocal();
  const u32 jThrow = emit(BcOp::JmpFalse);
  for (const bool ret : {true, false}) {
    if (!ret)
      patch(jThrow, curPc());
    emit(BcOp::StoreLocal, sentS);
    emit(BcOp::Pop);
    emit(BcOp::LoadLocal, itS);
    emit(BcOp::GetProp, addPropIC(ret ? rt.propReturn : rt.internProp("throw")));
    emit(BcOp::StoreLocal, methodS);
    const u32 jHas = emit(BcOp::JmpNotNullish);
    if (ret) {
      if (isAG) {
        emit(BcOp::LoadLocal, sentS);
        emit(BcOp::Await);
        emit(BcOp::StoreLocal, sentS);
        emit(BcOp::Pop);
      }
      emitExit({}, sentS);
    } else {
      if (isAG) {
        emitAsyncClose(itS, false);
      } else {
        emit(BcOp::LoadLocal, itS);
        emit(BcOp::IterTrack, kIterClose);
      }
      emitNative([](JSRuntime* r, JSVal, const JSVal*, u32) -> JSVal { r->throwTypeError("The iterator does not provide a 'throw' method."); });
      emit(BcOp::CallVal, addCallIC(), 0);
      emit(BcOp::Pop);
    }
    patch(jHas, curPc());
    emit(BcOp::LoadLocal, itS);
    emit(BcOp::LoadLocal, methodS);
    emit(BcOp::LoadLocal, sentS);
    emit(BcOp::CallMethod, addCallIC(), 1);
    if (isAG)
      emit(BcOp::Await);
    emit(BcOp::StoreLocal, stepS);
    emit(BcOp::IterTrack, kIterCheckResult);
    emit(BcOp::LoadLocal, stepS);
    if (!ret) {
      emit(BcOp::Jmp, gotStep);
      continue;
    }
    emit(BcOp::GetProp, addPropIC(rt.propDone));
    const u32 jDone = emit(BcOp::JmpTrue);
    emit(BcOp::Jmp, pass);
    patch(jDone, curPc());
    emit(BcOp::LoadLocal, stepS);
    emit(BcOp::GetProp, addPropIC(rt.propValue));
    emit(BcOp::StoreLocal, sentS);
    emit(BcOp::Pop);
    emitExit({}, sentS);
  }
}

// Leaves blocks from the inside to the first `finally`, which goes on with the exit at its end
void Compiler::emitExit(Exit ex, u32 retSlot) {
  size_t finDepth = 0;
  u32 tryDepth = 0;
  if (ex.kind != Exit::Return) {
    const LoopCtx& lc = fc->loops[ex.loop];
    finDepth = ex.kind == Exit::Continue && lc.contFinDepth != SIZE_MAX ? lc.contFinDepth : lc.finDepth;
    tryDepth = lc.tryDepth;
  }
  const u32 savedTry = fc->tryDepth;
  const auto savedFinallies = fc->activeFinallies;
  const auto leaveTry = [&](u32 depth) {
    for (; fc->tryDepth > depth; fc->tryDepth--)
      emit(BcOp::PopTry);
  };
  bool left = false;
  while (!left && fc->activeFinallies.size() > finDepth) {
    const CleanupItem item = fc->activeFinallies.back();
    fc->activeFinallies.pop_back();
    leaveTry(item.tryDepth);
    if (item.fin) {
      auto& exits = item.fin->exits;
      const size_t at = (size_t)(std::find(exits.begin(), exits.end(), ex) - exits.begin());
      if (at == exits.size())
        exits.push_back(ex);
      if (ex.kind == Exit::Return) {
        emit(BcOp::LoadLocal, retSlot);
        emit(BcOp::StoreLocal, item.fin->val);
        emit(BcOp::Pop);
      }
      emitWay(item.fin->way, 2 + (u32)at);
      item.fin->jumps.push_back(emit(BcOp::Jmp));
      left = true;
    } else if (item.dispSlot != UINT32_MAX) {
      emitDisposeSlot(item.dispSlot, item.isAsync);
    } else if (item.iterSlot != UINT32_MAX) {
      if (item.isAsync) {
        emitAsyncClose(item.iterSlot, false);
      } else {
        u32 jSkip = ~0u;
        if (item.iterLenSlot != UINT32_MAX) {
          emit(BcOp::LoadLocal, item.iterLenSlot);
          emitNum(0.0);
          emit(BcOp::BinOp, B_LT);
          jSkip = emit(BcOp::JmpFalse);
        }
        emit(BcOp::LoadLocal, item.iterSlot);
        emit(BcOp::IterTrack, kIterClose);
        if (jSkip != ~0u)
          patch(jSkip, curPc());
      }
    }
  }
  if (!left) {
    leaveTry(tryDepth);
    if (ex.kind == Exit::Return) {
      const auto value = [&] { emit(BcOp::LoadLocal, retSlot); };
      fc->proto->neverWaits ? emitSettled(natAsyncReturned, value) : value();
      if (givesThis())
        emitThisIfUndef();
      emit(BcOp::Ret);
    } else {
      const u32 jmp = emit(BcOp::Jmp);
      LoopCtx& lc = fc->loops[ex.loop];
      (ex.kind == Exit::Break ? lc.breaks : lc.conts).push_back(jmp);
    }
  }
  fc->tryDepth = savedTry;
  fc->activeFinallies = savedFinallies;
}

void Compiler::compileBlockBody(const Ast* blk, bool isProgramRoot) {
  bool hasUsing = false, isAsyncUsing = false;
  for (const Ast* ch : blk->list) {
    if (ch->kind == AstKind::VarDecl && (ch->op == T_USING || ch->op == T_AWAIT_USING)) {
      hasUsing = true;
      if (ch->op == T_AWAIT_USING)
        isAsyncUsing = true;
    }
  }
  hoistBlockDecls(blk);
  if (!hasUsing) {
    for (const Ast* ch : blk->list) {
      bool wasHoisted = (ch->kind == AstKind::Func && (!isProgramRoot || !ch->str.empty())) ||
                        (isProgramRoot && ch->kind == AstKind::Export && !ch->flag && ch->a &&
                         ch->a->kind == AstKind::Func && !ch->a->str.empty());
      if (!wasHoisted)
        compileStmt(ch);
      else if (ch->kind == AstKind::Func)
        emitBlockFnVar(ch);
    }
    return;
  }
  compileWithDisposal(isAsyncUsing, [&] {
    for (const Ast* ch : blk->list) {
      bool wasHoisted = (ch->kind == AstKind::Func && (!isProgramRoot || !ch->str.empty())) ||
                        (isProgramRoot && ch->kind == AstKind::Export && !ch->flag && ch->a &&
                         ch->a->kind == AstKind::Func && !ch->a->str.empty());
      if (!wasHoisted)
        compileStmt(ch);
      else if (ch->kind == AstKind::Func)
        emitBlockFnVar(ch);
    }
  });
}

// What `using` binds in the body is disposed after it
template <class Body>
void Compiler::compileWithDisposal(bool isAsyncUsing, Body&& body) {
  fc->proto->hasTry = true;
  u32 dispSlot = allocLocal();
  emit(BcOp::LoadGlobal, rt.internGlobal(isAsyncUsing ? "AsyncDisposableStack" : "DisposableStack"));
  emit(BcOp::Construct, addCallIC(), 0);
  emit(BcOp::StoreLocal, dispSlot);
  emit(BcOp::Pop);
  fc->activeDispSlots.push_back(dispSlot);
  addCleanup(CleanupItem{nullptr, dispSlot, isAsyncUsing});
  u32 pt = emit(BcOp::PushTry, 0, 1u);
  fc->tryDepth++;
  body();
  fc->tryDepth--;
  emit(BcOp::PopTry);
  fc->activeDispSlots.pop_back();
  fc->activeFinallies.pop_back();
  u32 jNormal = emit(BcOp::Jmp);
  patch(pt, curPc());
  u32 errTmp = allocLocal();
  emit(BcOp::GetThrown);
  emit(BcOp::StoreLocal, errTmp);
  emit(BcOp::Pop);
  emitDisposeSlotWithErr(dispSlot, isAsyncUsing, errTmp);
  patch(jNormal, curPc());
  emitDisposeSlot(dispSlot, isAsyncUsing);
}

void Compiler::emitBindName(const std::string& name, bool isDecl, int declOp) {
  if (!isDecl) {
    emitAssignVar(resolveRef(name));
    emit(BcOp::Pop);
    return;
  }
  if (declOp == T_VAR && emitVarInWith(name))
    return;
  if (isModuleName(name, declOp == T_VAR)) {
    emitSetModuleName(name);
    return;
  }
  bool isConst = (declOp == T_CONST || declOp == T_USING || declOp == T_AWAIT_USING);
  bool isVar = (declOp == T_VAR);
  if (isVar && fc->isGlobal && findLocalIn(fc, name) >= 0) {  // `catch (e) { var e = 1; }`
    emitStoreVar(resolveVar(name));
    emit(BcOp::Pop);
    return;
  }
  if (atGlobalScope() || (isVar && fc->isGlobal)) {
    u32 gid = rt.internScopeGlobal(name);
    if ((declOp == T_CONST || declOp == T_VAR || declOp == T_LET) && fc->loops.empty() && rt.globalConst[gid] == 0)
      rt.globalConst[gid] = 1;
    else
      rt.markGlobalConstMut(gid);
    emit(BcOp::StoreGlobal, gid, !isVar ? STORE_INIT : fc->proto->isStrict ? 1u : 0u);
    emit(BcOp::Pop);
    return;
  }
  if (isVar && fc->isEval && !fc->proto->isStrict) {
    if (isEvalVar(name)) {
      emit(BcOp::StoreUpval, fc->upvalMap.find(name)->second);
      emit(BcOp::Pop);
      return;
    }
    if (fc->evalParentGlobal) {
      u32 gid = rt.internScopeGlobal(name);
      if (gid < rt.globalConst.size())
        rt.markGlobalConstMut(gid);
      emit(BcOp::StoreGlobal, gid);
      emit(BcOp::Pop);
      return;
    }
  }
  bool cap = shouldBox(name);
  u32 slot = 0;
  if (isVar && !fc->scopes.empty()) {
    auto it = fc->scopes[0].find(name);
    if (it != fc->scopes[0].end()) {
      slot = it->second;
      cap = fc->localCaptured[slot];
    } else {
      slot = fc->proto->nlocals++;
      fc->localCaptured.push_back(cap);
      fc->localIsConst.push_back(false);
      fc->localReassigned.push_back(false);
      fc->localIsLexical.push_back(false);
      fc->localInitDone.push_back(true);
      fc->scopes[0][name] = slot;
      if (cap)
        emit(BcOp::AllocUpval, slot);
    }
    if (cap && !fc->loops.empty() && slot < fc->localReassigned.size())
      fc->localReassigned[slot] = true;
  } else if (!fc->scopes.empty() && fc->scopes.back().count(name)) {
    slot = fc->scopes.back()[name];
    cap = fc->localCaptured[slot];
    if (isConst)
      fc->localIsConst[slot] = true;
  } else {
    slot = allocLocal(name, cap, isConst, !isVar, true);
    if (cap)
      emit(BcOp::AllocUpval, slot);
  }
  emit(cap ? BcOp::StoreCell : BcOp::StoreLocal, slot);
  fc->localInitDone[slot] = true;
  emit(BcOp::Pop);
}

auto Compiler::preparePatTarget(const Ast* pat) -> PatTarget {
  pat = patTargetOf(pat);
  PatTarget t;
  const auto keep = [&](const Ast* e) {
    const u32 slot = allocLocal();
    compileExpr(e);
    emit(BcOp::StoreLocal, slot);
    emit(BcOp::Pop);
    return slot;
  };
  t.obj = keep(pat->a);
  if (pat->kind == AstKind::Index)
    t.key = keep(pat->b);
  return t;
}

[[gnu::noinline, gnu::cold]] void Compiler::compilePatBind(const Ast* pat, bool isDecl, int declOp) { compilePatBind(pat, isDecl, declOp, PatTarget()); }

[[gnu::noinline, gnu::cold]] void Compiler::compilePatBind(const Ast* pat, bool isDecl, int declOp, PatTarget target) {
  rt.checkStack();
  if (!pat) {
    emit(BcOp::Pop);
    return;
  }
  const PlaceScope place(this, pat->pos);
  if (!isDecl && pat->kind == AstKind::Ident && fc->proto->isStrict && isStrictBadIdent(pat->str))
    rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
  if (pat->kind == AstKind::Ident) {
    emitBindName(pat->str, isDecl, declOp);
    return;
  }
  if (pat->kind == AstKind::AssignPat || (!isDecl && pat->kind == AstKind::Assign && pat->op == '=')) {
    emit(BcOp::Dup);
    emitVal(JS_UNDEF);
    emit(BcOp::BinOp, B_SEQ);
    u32 jf = emit(BcOp::JmpFalse);
    emit(BcOp::Pop);
    compileExpr(pat->b);
    patch(jf, curPc());
    compilePatBind(pat->a, isDecl, declOp, target);
    return;
  }
  if (!isDecl && pat->kind == AstKind::Member) {
    u32 valS = allocLocal();
    emit(BcOp::StoreLocal, valS);
    emit(BcOp::Pop);
    if (target.obj != UINT32_MAX)
      emit(BcOp::LoadLocal, target.obj);
    else
      compileExpr(pat->a);
    emit(BcOp::LoadLocal, valS);
    emitSetMember(memberRef(pat));
    emit(BcOp::Pop);
    return;
  }
  if (!isDecl && pat->kind == AstKind::Index) {
    u32 valS = allocLocal();
    emit(BcOp::StoreLocal, valS);
    emit(BcOp::Pop);
    if (target.obj != UINT32_MAX) {
      emit(BcOp::LoadLocal, target.obj);
      emit(BcOp::LoadLocal, target.key);
    } else {
      compileExpr(pat->a);
      compileExpr(pat->b);
    }
    emit(BcOp::LoadLocal, valS);
    emit(BcOp::SetElem, addElemIC());
    emit(BcOp::Pop);
    return;
  }
  if (pat->kind == AstKind::ArrPat || pat->kind == AstKind::ArrLit) {
    if (pat->kind == AstKind::ArrLit && pat->flag)
      rt.throwSyntaxError("Rest element must be last element");
    const auto plain = [](const Ast* el) { return !el || el->kind == AstKind::Ident || ((el->kind == AstKind::RestPat || el->kind == AstKind::Spread) && el->a && el->a->kind == AstKind::Ident); };
    emit(BcOp::IterStart, std::all_of(pat->list.begin(), pat->list.end(), plain) ? 0u : 2u);
    u32 srcS = allocLocal(), lenS = allocLocal();
    emit(BcOp::StoreLocal, srcS);
    emit(BcOp::IterLen);
    emit(BcOp::StoreLocal, lenS);
    emit(BcOp::Pop);
    // Values that have an index have a length, all others come from the iterator
    const auto jmpIndexed = [&] {
      emit(BcOp::LoadLocal, lenS);
      emitNum(0.0);
      emit(BcOp::BinOp, B_LT);
      return emit(BcOp::JmpFalse);
    };
    bool open = false;
    const auto step = [&](PatStep what, size_t i) {
      emit(BcOp::LoadLocal, srcS);
      emit(BcOp::GetIter, 2 + 2 * (u32)what + (i == 0 && !open));
    };
    for (size_t i = 0; i < pat->list.size(); i++) {
      const Ast* el = pat->list[i];
      const bool rest = el && (el->kind == AstKind::RestPat || el->kind == AstKind::Spread);
      if (rest && i + 1 < pat->list.size())
        rt.throwSyntaxError("Rest element must be last element");
      // The iterator is open before the first target is evaluated
      PatTarget target;
      const bool member = !isDecl && el && hasPatTarget(rest ? el->a : el);
      if (member) {
        if (i == 0) {
          const u32 jIndexed = jmpIndexed();
          emit(BcOp::LoadLocal, srcS);
          emit(BcOp::IterTrack, kIterOpen);
          patch(jIndexed, curPc());
          open = true;
        }
        target = preparePatTarget(rest ? el->a : el);
      }
      const u32 jIndexed = jmpIndexed();
      step(!el ? PatStep::Skip : rest ? PatStep::Rest : PatStep::Value, i);
      if (!el) {
        emit(BcOp::Pop);
        patch(jIndexed, curPc());
        continue;
      }
      const u32 jEnd = emit(BcOp::Jmp);
      patch(jIndexed, curPc());
      emit(BcOp::LoadLocal, srcS);
      if (rest) {
        emit(BcOp::SliceRest, (u32)i);
      } else {
        emitNum((double)i);
        emit(BcOp::GetElem, addElemIC());
      }
      patch(jEnd, curPc());
      compilePatBind(rest ? el->a : el, isDecl, declOp, target);
    }
    const u32 jIndexed = jmpIndexed();
    emit(BcOp::LoadLocal, srcS);
    emit(BcOp::IterTrack, pat->list.empty() ? kIterClose : kIterCloseOpen);
    patch(jIndexed, curPc());
    return;
  }
  if (pat->kind == AstKind::ObjPat || pat->kind == AstKind::ObjLit) {
    if (pat->kind == AstKind::ObjLit && pat->flag)
      rt.throwSyntaxError("Rest element must be last element");
    if (pat->props().empty() || pat->props()[0].isSpread || pat->props()[0].keyExpr) {
      emit(BcOp::Dup);
      const u32 jOk = emit(BcOp::JmpNotNullish);
      emitNative([](JSRuntime* r, JSVal, const JSVal* a, u32) -> JSVal {
        const std::string v = r->toString(a[0]);
        r->throwTypeError("Cannot destructure '" + v + "' as it is " + v + ".");
      });
      emit(BcOp::Swap);
      emit(BcOp::CallVal, addCallIC(), 1);
      patch(jOk, curPc());
    }
    if (pat->props().empty()) {
      emit(BcOp::Pop);
      return;
    }
    u32 srcS = allocLocal();
    emit(BcOp::StoreLocal, srcS);
    emit(BcOp::Pop);
    OnFrame<std::vector<u32>> excl(&rt), keySlots(&rt);
    const bool hasRest = pat->props().back().isSpread;
    for (size_t pi = 0; pi < pat->props().size(); pi++) {
      const auto& p = pat->props()[pi];
      if (p.isSpread) {
        if (pi + 1 < pat->props().size())
          rt.throwSyntaxError("Rest element must be last element");
        if (p.val && (p.val->kind == AstKind::ObjLit || p.val->kind == AstKind::ArrLit ||
                      p.val->kind == AstKind::ObjPat || p.val->kind == AstKind::ArrPat)) {
          if (p.val->kind == AstKind::ObjLit)
            for (const auto& sp : p.val->props())
              if (sp.val && sp.val->kind == AstKind::AssignPat)
                rt.throwSyntaxError("Invalid shorthand property initializer");
          rt.throwSyntaxError("Invalid destructuring assignment target");
        }
        const PatTarget target = !isDecl && hasPatTarget(p.val) ? preparePatTarget(p.val) : PatTarget();
        if (keySlots.empty()) {
          fc->proto->objLits.push_back(excl);
          emit(BcOp::LoadLocal, srcS);
          emit(BcOp::ObjRest, (u32)fc->proto->objLits.size() - 1);
        } else {
          emitNative(natObjRest);
          emit(BcOp::LoadLocal, srcS);
          for (u32 pid : excl)
            emitVal(rt.propKeyToVal(pid));
          for (u32 slot : keySlots)
            emit(BcOp::LoadLocal, slot);
          emit(BcOp::CallVal, addCallIC(), (u32)(1 + excl.size() + keySlots.size()));
        }
        compilePatBind(p.val, isDecl, declOp, target);
        break;
      }
      u32 keyS = UINT32_MAX;
      PatTarget target;
      const bool member = !isDecl && hasPatTarget(p.val);
      if (p.keyExpr && (hasRest || member)) {
        keyS = allocLocal();
        emitNative(natToPropKey);
        compileExpr(p.keyExpr);
        emit(BcOp::CallVal, addCallIC(), 1);
        emit(BcOp::StoreLocal, keyS);
        emit(BcOp::Pop);
        if (hasRest)
          keySlots.push_back(keyS);
      }
      if (member)
        target = preparePatTarget(p.val);
      emit(BcOp::LoadLocal, srcS);
      if (p.keyExpr) {
        if (keyS != UINT32_MAX)
          emit(BcOp::LoadLocal, keyS);
        else
          compileExpr(p.keyExpr);
        emit(BcOp::GetElem, addElemIC());
      } else {
        u32 pid = rt.internProp(p.key);
        excl.push_back(pid);
        emit(BcOp::GetProp, addPropIC(pid));
      }
      compilePatBind(p.val, isDecl, declOp, target);
    }
    return;
  }
  if (!isDecl) {
    if (pat->kind != AstKind::Call)
      rt.throwSyntaxError("Invalid left-hand side in assignment");
    emit(BcOp::Pop);
    emit(BcOp::ThrowConst, 1);
    return;
  }
  emit(BcOp::Pop);
}

void Compiler::compileVarDecl(const Ast* s) {
  bool isUsing = (s->op == T_USING || s->op == T_AWAIT_USING);
  for (const auto& vi : s->vars()) {
    if (vi.pat) {
      if (vi.init)
        compileExpr(vi.init);
      else
        emitVal(JS_UNDEF);
      compilePatBind(vi.pat, true, s->op);
      continue;
    }
    if (isUsing && !fc->activeDispSlots.empty()) {
      emit(BcOp::LoadLocal, fc->activeDispSlots.back());
      emit(BcOp::Dup);
      emit(BcOp::GetProp, addPropIC(rt.internProp("use")));
      if (vi.init)
        compileExpr(vi.init);
      else
        emitVal(JS_UNDEF);
      emit(BcOp::CallMethod, addCallIC(), 1);
      emitBindName(vi.name, true, T_CONST);
      continue;
    }
    if (s->op == T_VAR && vi.init && hasAnyWith()) {
      const VarRef r = resolveRef(vi.name);
      if (r.kind == VarKind::With) {
        const u32 base = emitWithBase(r);
        compileExpr(vi.init);
        emitAssignRef(r, base);
        emit(BcOp::Pop);
        continue;
      }
    }
    if (!atGlobalScope() && !(s->op == T_VAR && (fc->isGlobal || (fc->isEval && !fc->proto->isStrict))) && vi.init && shouldBox(vi.name) &&
        !isModuleName(vi.name, s->op == T_VAR)) {
      bool isVar = (s->op == T_VAR);
      bool isConst = (s->op == T_CONST || s->op == T_USING || s->op == T_AWAIT_USING);
      u32 slot = 0;
      if (isVar && !fc->scopes.empty()) {
        auto it = fc->scopes[0].find(vi.name);
        if (it != fc->scopes[0].end()) {
          slot = it->second;
        } else {
          slot = fc->proto->nlocals++;
          fc->localCaptured.push_back(true);
          fc->localIsConst.push_back(false);
          fc->localReassigned.push_back(false);
          fc->localIsLexical.push_back(false);
          fc->localInitDone.push_back(true);
          fc->scopes[0][vi.name] = slot;
          emit(BcOp::AllocUpval, slot);
        }
        if (!fc->loops.empty() && slot < fc->localReassigned.size())
          fc->localReassigned[slot] = true;
      } else if (!fc->scopes.empty() && fc->scopes.back().count(vi.name)) {
        slot = fc->scopes.back()[vi.name];
        if (isConst)
          fc->localIsConst[slot] = true;
      } else {
        slot = allocLocal(vi.name, true, isConst, !isVar, false);
        emit(BcOp::AllocUpval, slot);
        emitVal(JS_TDZ);
        emit(BcOp::StoreCell, slot);
        emit(BcOp::Pop);
      }
      compileExpr(vi.init);
      emit(BcOp::StoreCell, slot);
      fc->localInitDone[slot] = true;
      emit(BcOp::Pop);
      continue;
    }
    if (s->op == T_VAR && !vi.init) {
      if (isVarGlobal(vi.name)) {
        u32 gid = rt.internScopeGlobal(vi.name);
        if (gid < rt.globalConst.size())
          rt.markGlobalConstMut(gid);
        emitVal(JS_UNDEF);
        emit(BcOp::StoreGlobal, gid, 2u);
        emit(BcOp::Pop);
      } else if (!fc->scopes.empty() && !fc->scopes[0].count(vi.name) && !isEvalVar(vi.name) && !isModuleName(vi.name, true)) {
        bool cap = shouldBox(vi.name);
        u32 slot = fc->proto->nlocals++;
        fc->localCaptured.push_back(cap);
        fc->localIsConst.push_back(false);
        fc->localReassigned.push_back(false);
        fc->localIsLexical.push_back(false);
        fc->localInitDone.push_back(true);
        fc->scopes[0][vi.name] = slot;
        if (cap)
          emit(BcOp::AllocUpval, slot);
        emitVal(JS_UNDEF);
        emit(cap ? BcOp::StoreCell : BcOp::StoreLocal, slot);
        emit(BcOp::Pop);
      }
      continue;
    }
    if (vi.init)
      compileExpr(vi.init);
    else
      emitVal(JS_UNDEF);
    emitBindName(vi.name, true, s->op);
  }
}

// Statements with the value `undefined` if nothing in them has one. Others keep the value of the one before
bool Compiler::hasOwnValue(AstKind k) {
  switch (k) {
  case AstKind::If:
  case AstKind::For:
  case AstKind::ForOf:
  case AstKind::ForIn:
  case AstKind::While:
  case AstKind::DoWhile:
  case AstKind::Switch:
  case AstKind::With:
  case AstKind::Try: return true;
  default: return false;
  }
}

[[gnu::noinline, gnu::cold]] void Compiler::compileStmt(const Ast* s) {
  rt.checkStack();
  if (!s)
    return;
  const PlaceScope place(this, s->pos);
  if (hasOwnValue(s->kind))
    clearResult();
  switch (s->kind) {
  case AstKind::Block:
    pushScope(s);
    compileBlockBody(s, false);
    fc->scopes.pop_back();
    return;
  case AstKind::VarDecl:
    compileVarDecl(s);
    return;
  case AstKind::Func:
    if (!s->str.empty()) {
      compileFuncExpr(s);
      if (fc->blockFns.count(s) && !isVarGlobal(s->str)) {  // if (x) function f() {}
        emitStoreFnVar(s->str);
        return;
      }
      emitStoreVar(resolveVar(s->str));
      emit(BcOp::Pop);
    }
    return;
  case AstKind::Class:
    compileClass(s, false);
    return;
  case AstKind::ExprStmt:
    compileExpr(s->a);
    if (fc->evalResSlot != UINT32_MAX)
      emit(BcOp::StoreLocal, fc->evalResSlot);
    emit(BcOp::Pop);
    return;
  case AstKind::With: {
    if (fc->proto->isStrict)
      rt.throwSyntaxError("Strict mode code may not include a with statement");
    std::string wname = "\x01with$" + std::to_string(rt.withSeq++);
    u32 ws = allocLocal("", true);
    emit(BcOp::AllocUpval, ws);
    compileExpr(s->a);
    emit(BcOp::WithObj);
    emit(BcOp::StoreCell, ws);
    emit(BcOp::Pop);
    fc->withSlots.push_back(FnCtx::WithBinding{wname, ws, fc->scopes.size()});
    compileStmt(s->b);
    fc->withSlots.pop_back();
    return;
  }
  case AstKind::Labeled: {
    bool isLoopOrSw = s->a && (s->a->kind == AstKind::While || s->a->kind == AstKind::DoWhile ||
                               s->a->kind == AstKind::For || s->a->kind == AstKind::ForOf ||
                               s->a->kind == AstKind::ForIn || s->a->kind == AstKind::Switch ||
                               s->a->kind == AstKind::Labeled);
    if (isLoopOrSw) {
      fc->pendingLabels.push_back(s->str);
      compileStmt(s->a);
      return;
    }
    auto lbls = std::move(fc->pendingLabels);
    fc->pendingLabels.clear();
    lbls.push_back(s->str);
    fc->loops.push_back(LoopCtx{true, true, fc->tryDepth, fc->activeFinallies.size(), std::move(lbls), {}, {}});
    compileStmt(s->a);
    u32 endPc = curPc();
    for (u32 p : fc->loops.back().breaks)
      patch(p, endPc);
    fc->loops.pop_back();
    return;
  }
  case AstKind::Import: {
    if (fc->preEmittedEsm.count(s))
      return;
    emitLoadVar(resolveVar("__rv_esm_import"));
    emitVal(fromPtr(TAG_STR, rt.newString(s->str, true)));
    emit(BcOp::CallVal, addCallIC(), 1);
    if (s->imports().empty()) {
      emit(BcOp::Pop);
      return;
    }
    std::string modVar = "__imp_" + std::to_string(importSeq++);
    if (fc->isGlobal) {
      u32 gid = rt.internScopeGlobal(modVar);
      emit(BcOp::StoreGlobal, gid, STORE_INIT);
      emit(BcOp::Pop);
    } else {
      u32 modS = allocLocal(modVar, true);
      emit(BcOp::AllocUpval, modS);
      emit(BcOp::StoreCell, modS);
      emit(BcOp::Pop);
    }
    for (const auto& sp : s->imports())
      fc->liveImports[sp.local] = FnCtx::LiveImportRef{modVar, sp.isNamespace ? 0u : rt.internProp(sp.imported),
                                                       sp.isDefault, sp.isNamespace};
    return;
  }
  case AstKind::Export: {
    if (fc->preEmittedEsm.count(s))
      return;
    if (s->flag) {
      // export default expr/fn/class
      emitLoadVar(exportsVar());
      emitVal(JS_TRUE);
      emit(BcOp::SetProp, addPropIC(rt.propEsModule));
      emit(BcOp::Pop);
      if (s->a && s->a->kind == AstKind::Class && !s->a->str.empty()) {
        compileClass(s->a, false);
        emitLoadVar(exportsVar());
        emitLoadVar(resolveVar(s->a->str));
        emit(BcOp::SetProp, addPropIC(rt.propDefault));
        emit(BcOp::Pop);
        return;
      }
      emitLoadVar(exportsVar());
      if (s->a && s->a->kind == AstKind::Func)
        compileFuncExpr(s->a);
      else if (s->a && s->a->kind == AstKind::Class)
        compileClass(s->a, true);
      else
        compileExpr(s->a);
      emit(BcOp::SetProp, addPropIC(rt.propDefault));
      emit(BcOp::Pop);
      return;
    }
    if (!s->str.empty()) {
      std::string modVar = "__imp_" + std::to_string(importSeq++);
      emitLoadVar(resolveVar("__rv_esm_import"));
      emitVal(fromPtr(TAG_STR, rt.newString(s->str, true)));
      emit(BcOp::CallVal, addCallIC(), 1);
      if (fc->isGlobal) {
        emit(BcOp::StoreGlobal, rt.internScopeGlobal(modVar), STORE_INIT);
      } else {
        u32 modS = allocLocal(modVar, true);
        emit(BcOp::AllocUpval, modS);
        emit(BcOp::StoreCell, modS);
      }
      emit(BcOp::Pop);
      if (!s->imports().empty()) {
        for (const auto& sp : s->imports())
          emitReexportGetter(sp.imported, modVar, sp.local, false);
      } else if (!s->str2().empty()) {
        emitReexportGetter(s->str2(), modVar, "", true);
      } else {
        emitNative(natExportStar);
        emitLoadVar(exportsVar());
        emitLoadVar(resolveVar(modVar));
        emit(BcOp::CallVal, addCallIC(), 2);
        emit(BcOp::Pop);
      }
      return;
    }
    if (!s->imports().empty()) {
      for (const auto& sp : s->imports())
        emitLiveExportGetter(sp.imported, sp.local);
      return;
    }
    if (s->a && s->a->kind == AstKind::VarDecl) {
      compileVarDecl(s->a);
      return;
    }
    if (s->a && s->a->kind == AstKind::Class) {
      compileClass(s->a, false);
      return;
    }
    if (s->a && s->a->kind == AstKind::Func && !s->a->str.empty()) {
      compileFuncExpr(s->a);
      emitStoreVar(resolveVar(s->a->str));
      emit(BcOp::Pop);
    }
    return;
  }
  case AstKind::Return: {
    // A `finally` can still call super()
    const bool late = !fc->activeFinallies.empty() && givesThis();
    if (s->a) {
      compileExpr(s->a);
      if (fc->proto->isGen && fc->proto->isAsync)
        emit(BcOp::Await);
      if (!late && givesThis())
        emitThisIfUndef();
    } else if (!late && fc->proto && fc->proto->isDerivedCtor)
      emitLoadThis();
    else
      emitVal(JS_UNDEF);
    if (!fc->activeFinallies.empty() || fc->tryDepth > 0) {
      u32 tmp = allocLocal();
      emit(BcOp::StoreLocal, tmp);
      emit(BcOp::Pop);
      emitExit({}, tmp);
      return;
    }
    emit(BcOp::Ret);
    return;
  }
  case AstKind::Throw:
    compileExpr(s->a);
    emit(BcOp::Throw);
    return;
  case AstKind::If: {
    OnFrame<std::vector<u32>> endJmps(&rt);
    const Ast* cur = s;
    while (cur && cur->kind == AstKind::If) {
      compileExpr(cur->a);
      u32 jf = emit(BcOp::JmpFalse);
      compileStmt(cur->b);
      if (cur->c) {
        endJmps.push_back(emit(BcOp::Jmp));
        patch(jf, curPc());
        cur = cur->c;
      } else {
        patch(jf, curPc());
        cur = nullptr;
      }
    }
    if (cur)
      compileStmt(cur);
    u32 endPc = curPc();
    for (u32 je : endJmps)
      patch(je, endPc);
    return;
  }
  case AstKind::While: {
    fc->proto->hasLoops = true;
    auto lbls = std::move(fc->pendingLabels);
    fc->pendingLabels.clear();
    u32 hdr = curPc();
    compileExpr(s->a);
    u32 jf = emit(BcOp::JmpFalse);
    fc->loops.push_back(LoopCtx{false, false, fc->tryDepth, fc->activeFinallies.size(), std::move(lbls), {}, {}});
    compileStmt(s->b);
    emit(BcOp::Jmp, hdr);
    u32 endPc = curPc();
    patch(jf, endPc);
    for (u32 p : fc->loops.back().breaks)
      patch(p, endPc);
    for (u32 p : fc->loops.back().conts)
      patch(p, hdr);
    fc->loops.pop_back();
    return;
  }
  case AstKind::DoWhile: {
    fc->proto->hasLoops = true;
    auto lbls = std::move(fc->pendingLabels);
    fc->pendingLabels.clear();
    u32 body = curPc();
    fc->loops.push_back(LoopCtx{false, false, fc->tryDepth, fc->activeFinallies.size(), std::move(lbls), {}, {}});
    compileStmt(s->b);
    u32 condPc = curPc();
    compileExpr(s->a);
    emit(BcOp::JmpTrue, body);
    u32 endPc = curPc();
    for (u32 p : fc->loops.back().breaks)
      patch(p, endPc);
    for (u32 p : fc->loops.back().conts)
      patch(p, condPc);
    fc->loops.pop_back();
    return;
  }
  case AstKind::For: {
    if (s->a && s->a->kind == AstKind::VarDecl && s->a->op != T_VAR)
      checkLoopNames(s, s->d);
    if (s->a && s->a->kind == AstKind::VarDecl && (s->a->op == T_USING || s->a->op == T_AWAIT_USING) && disposedFor != s) {
      disposedFor = s;
      compileWithDisposal(s->a->op == T_AWAIT_USING, [&] { compileStmt(s); });
      return;
    }
    fc->proto->hasLoops = true;
    auto lbls = std::move(fc->pendingLabels);
    fc->pendingLabels.clear();
    pushScope(s);
    // ES6 §13.7.4.8 per-iteration lexical environment for captured `for (let/const ...)` bindings
    OnFrame<std::vector<u32>> perIterCells(&rt);
    auto copyIterCells = [&]() {
      for (u32 csl : perIterCells) {
        emit(BcOp::LoadCell, csl);
        emit(BcOp::AllocUpval, csl);
        emit(BcOp::StoreCell, csl);
        emit(BcOp::Pop);
      }
    };
    if (s->a) {
      if (s->a->kind == AstKind::VarDecl) {
        compileVarDecl(s->a);
        if (s->a->op == T_LET || s->a->op == T_CONST) {
          auto addCell = [&](const std::string& nm) {
            auto it = fc->scopes.back().find(nm);
            if (it != fc->scopes.back().end() && fc->localCaptured[it->second])
              perIterCells.push_back(it->second);
          };
          for (const auto& vi : s->a->vars())
            if (vi.pat)
              forEachPatName(vi.pat, addCell);
            else if (!vi.name.empty())
              addCell(vi.name);
        }
      } else {
        compileExpr(s->a);
        emit(BcOp::Pop);
      }
    }
    // Closures of the initializer keep its environment, the first iteration gets a copy
    if (!perIterCells.empty()) {
      OnFrame<std::unordered_set<std::string_view>> initRefs(&rt);
      collectRefs(s->a, initRefs, false);
      if (!initRefs.empty() || hasDirectEval(s->a))
        copyIterCells();
    }
    u32 hdr = curPc(), jf = ~0u;
    if (s->b) {
      compileExpr(s->b);
      jf = emit(BcOp::JmpFalse);
    }
    u32 body = curPc();
    fc->loops.push_back(LoopCtx{false, false, fc->tryDepth, fc->activeFinallies.size(), std::move(lbls), {}, {}});
    compileStmt(s->d);
    u32 stepPc = curPc();
    copyIterCells();
    if (s->c) {
      compileExpr(s->c);
      emit(BcOp::Pop);
    }
    emit(BcOp::Jmp, hdr);
    u32 endPc = curPc();
    if (jf != ~0u)
      patch(jf, endPc);
    for (u32 p : fc->loops.back().breaks)
      patch(p, endPc);
    for (u32 p : fc->loops.back().conts)
      patch(p, stepPc);
    fc->loops.pop_back();

    // Detect counted for-loop for hoisted-bounds unboxed TypedArray JIT!
    if (!hasAnyWith() && s->b && s->c && jf != ~0u && s->b->kind == AstKind::Binary &&
        (s->b->op == '<' || s->b->op == T_LE) && s->b->a->kind == AstKind::Ident) {
      VarRef iv = resolveVar(s->b->a->str);
      if (iv.kind == VarKind::Local) {
        u32 bndLoc = UINT32_MAX, bndUv = UINT32_MAX;
        double bndConst = 0.0;
        bool okBnd = false;
        if (s->b->b->kind == AstKind::Ident) {
          VarRef br = resolveVar(s->b->b->str);
          if (br.kind == VarKind::Local) {
            bndLoc = br.idx;
            okBnd = true;
          } else if (br.kind == VarKind::Upval) {
            bndUv = br.idx;
            okBnd = true;
          }
        } else if (s->b->b->kind == AstKind::Num) {
          bndConst = s->b->b->num;
          okBnd = true;
        }
        u32 stepLoc = UINT32_MAX;
        i32 stepConst = 1;
        bool okStep = false;
        if (s->c->kind == AstKind::Update && s->c->op == T_INC && s->c->a->kind == AstKind::Ident &&
            s->c->a->str == s->b->a->str) {
          stepConst = 1;
          okStep = true;
        } else if (s->c->kind == AstKind::Assign && s->c->op == T_PLUSEQ &&
                   s->c->a->kind == AstKind::Ident && s->c->a->str == s->b->a->str) {
          if (s->c->b->kind == AstKind::Num && s->c->b->num > 0 && (double)(i32)s->c->b->num == s->c->b->num) {
            stepConst = (i32)s->c->b->num;
            okStep = true;
          } else if (s->c->b->kind == AstKind::Ident) {
            VarRef sr = resolveVar(s->c->b->str);
            if (sr.kind == VarKind::Local) {
              stepLoc = sr.idx;
              okStep = true;
            }
          }
        } else if (s->c->kind == AstKind::Assign && s->c->op == '=' &&
                   s->c->a->kind == AstKind::Ident && s->c->a->str == s->b->a->str &&
                   s->c->b->kind == AstKind::Binary && s->c->b->op == '+') {
          const Ast* rhs = nullptr;
          if (s->c->b->a->kind == AstKind::Ident && s->c->b->a->str == s->b->a->str)
            rhs = s->c->b->b;
          else if (s->c->b->b->kind == AstKind::Ident && s->c->b->b->str == s->b->a->str)
            rhs = s->c->b->a;
          if (rhs && rhs->kind == AstKind::Num && rhs->num > 0 && (double)(i32)rhs->num == rhs->num) {
            stepConst = (i32)rhs->num;
            okStep = true;
          } else if (rhs && rhs->kind == AstKind::Ident) {
            VarRef sr = resolveVar(rhs->str);
            if (sr.kind == VarKind::Local) {
              stepLoc = sr.idx;
              okStep = true;
            }
          }
        }
        if (okBnd && okStep)
          fc->proto->loops.push_back(ForLoopHint{hdr, body, stepPc, endPc, iv.idx, bndLoc, stepLoc,
                                                 s->b->op == T_LE, stepConst, bndConst, false, UINT32_MAX, UINT32_MAX, bndUv});
      }
    }
    fc->scopes.pop_back();
    return;
  }
  case AstKind::ForOf:
  case AstKind::ForIn: {
    if (s->op && s->op != T_VAR)
      checkLoopNames(s, s->b);
    fc->proto->hasLoops = true;
    auto lbls = std::move(fc->pendingLabels);
    fc->pendingLabels.clear();
    bool isOf = (s->kind == AstKind::ForOf);
    bool isForAwait = isOf && s->flag;
    if (!isOf && s->d) {
      if (fc->proto->isStrict)
        rt.throwSyntaxError("for-in loop head declarations may not have initializers");
      compileExpr(s->d);
      emitBindName(s->str, true, T_VAR);
    }
    pushScope(s);
    if (isForAwait) {
      bool isUsingFor = (s->op == T_USING || s->op == T_AWAIT_USING);
      bool isAsyncUsingFor = (s->op == T_AWAIT_USING);
      u32 iterS = allocLocal(), stepS = allocLocal();
      compileLoopHead(s);
      emit(BcOp::GetIter, 1);  // async iterator (or AsyncFromSyncIterator wrapper)
      emit(BcOp::StoreLocal, iterS);
      emit(BcOp::Pop);
      const u32 nextS = allocLocal();
      emitReadNext(iterS, nextS);
      VarRef vref{};
      if (!s->c) {
        if (s->op != 0 && s->op != T_VAR) {
          bool cap = shouldBox(s->str);
          bool isConst = (s->op == T_CONST || s->op == T_USING || s->op == T_AWAIT_USING);
          u32 vs = allocLocal(s->str, cap, isConst, true, true);
          if (cap)
            emit(BcOp::AllocUpval, vs);
          vref = {cap ? VarKind::Cell : VarKind::Local, vs};
        } else if (s->op != 0 && fc->isGlobal && !hasAnyWith()) {
          vref = {VarKind::Global, rt.internScopeGlobal(s->str)};
        } else
          vref = resolveRef(s->str);
      }
      u32 hdr = curPc();
      emitIterNext(iterS, nextS);
      emit(BcOp::CallMethod, addCallIC(), 0);
      emit(BcOp::Await);
      emit(BcOp::StoreLocal, stepS);
      emitIterDone();
      u32 jDone = emit(BcOp::JmpTrue);
      emit(BcOp::LoadLocal, stepS);
      emit(BcOp::GetProp, addPropIC(rt.propValue));
      emit(BcOp::StoreLocal, stepS);
      emit(BcOp::Pop);
      size_t breakFinD = fc->activeFinallies.size();
      addCleanup(CleanupItem{nullptr, UINT32_MAX, true, iterS, UINT32_MAX});
      fc->loops.push_back(LoopCtx{false, false, fc->tryDepth, breakFinD, std::move(lbls), {}, {}, fc->activeFinallies.size()});
      fc->proto->hasTry = true;
      const u32 ptBody = emit(BcOp::PushTry, 0, 1u);
      fc->tryDepth++;
      u32 dispSlot = UINT32_MAX, pt = ~0u;
      if (isUsingFor) {
        fc->proto->hasTry = true;
        dispSlot = allocLocal();
        emit(BcOp::LoadGlobal, rt.internGlobal(isAsyncUsingFor ? "AsyncDisposableStack" : "DisposableStack"));
        emit(BcOp::Construct, addCallIC(), 0);
        emit(BcOp::StoreLocal, dispSlot);
        emit(BcOp::Pop);
        addCleanup(CleanupItem{nullptr, dispSlot, isAsyncUsingFor});
        pt = emit(BcOp::PushTry, 0, 1u);
        fc->tryDepth++;
        emit(BcOp::LoadLocal, dispSlot);
        emit(BcOp::Dup);
        emit(BcOp::GetProp, addPropIC(rt.internProp("use")));
        emit(BcOp::LoadLocal, stepS);
        emit(BcOp::CallMethod, addCallIC(), 1);
      } else {
        emit(BcOp::LoadLocal, stepS);
      }
      if (s->c) {
        if (s->op != 0 && s->op != T_VAR)
          forEachPatName(s->c, [&](const std::string& nm) {
            auto it = fc->scopes.back().find(nm);
            if (it != fc->scopes.back().end() && fc->localCaptured[it->second])
              emit(BcOp::AllocUpval, it->second);
          });
        compilePatBind(s->c, s->op != 0, s->op);
      } else {
        if (s->op != 0 && s->op != T_VAR && vref.kind == VarKind::Cell)
          emit(BcOp::AllocUpval, vref.idx);
        if (s->op != 0 && vref.kind != VarKind::With)
          emitStoreVar(vref);
        else
          emitAssignVar(vref);
        emit(BcOp::Pop);
      }
      compileStmt(s->b);
      if (isUsingFor) {
        fc->tryDepth--;
        emit(BcOp::PopTry);
        fc->activeFinallies.pop_back();
        u32 jNorm = emit(BcOp::Jmp);
        patch(pt, curPc());
        u32 errTmp = allocLocal();
        emit(BcOp::GetThrown);
        emit(BcOp::StoreLocal, errTmp);
        emit(BcOp::Pop);
        emitDisposeSlotWithErr(dispSlot, isAsyncUsingFor, errTmp);
        patch(jNorm, curPc());
        emitDisposeSlot(dispSlot, isAsyncUsingFor);
      }
      fc->tryDepth--;
      emit(BcOp::PopTry);
      u32 contPc = curPc();
      emit(BcOp::Jmp, hdr);
      // An error in the body, or return() of this generator
      patch(ptBody, curPc());
      const u32 errS = allocLocal();
      emit(BcOp::GetThrown);
      emit(BcOp::StoreLocal, errS);
      emitVal(JS_RET_SENTINEL);
      emit(BcOp::BinOp, B_SEQ);
      const u32 jError = emit(BcOp::JmpFalse);
      emitAsyncClose(iterS, false);
      const u32 jClosed = emit(BcOp::Jmp);
      patch(jError, curPc());
      emitAsyncClose(iterS, true);
      patch(jClosed, curPc());
      emit(BcOp::LoadLocal, errS);
      emit(BcOp::Throw, 1);
      u32 endPc = curPc();
      patch(jDone, endPc);
      for (u32 p : fc->loops.back().breaks)
        patch(p, endPc);
      for (u32 p : fc->loops.back().conts)
        patch(p, contPc);
      fc->loops.pop_back();
      fc->activeFinallies.pop_back();
      fc->scopes.pop_back();
      return;
    }
    u32 iterS = allocLocal(), lenS = allocLocal(), idxS = allocLocal();
    const u32 objS = isOf ? 0 : allocLocal(), keyS = isOf ? 0 : allocLocal();
    compileLoopHead(s);
    if (isOf) {
      emit(BcOp::IterStart, 1);
    } else {
      emit(BcOp::StoreLocal, objS);
      emit(BcOp::GetKeys);
    }
    emit(BcOp::StoreLocal, iterS);
    emit(BcOp::IterLen);
    emit(BcOp::StoreLocal, lenS);
    emit(BcOp::Pop);
    const u32 nextS = isOf ? allocLocal() : 0;
    if (isOf) {
      emit(BcOp::LoadLocal, lenS);
      emitNum(-1.0);
      emit(BcOp::BinOp, B_SEQ);
      const u32 jNoNext = emit(BcOp::JmpFalse);
      emitReadNext(iterS, nextS);
      patch(jNoNext, curPc());
    }
    emitNum(0.0);
    emit(BcOp::StoreLocal, idxS);
    emit(BcOp::Pop);
    VarRef vref{};
    if (!s->c) {
      if (s->op != 0 && s->op != T_VAR) {
        bool cap = shouldBox(s->str);
        bool isConst = (s->op == T_CONST || s->op == T_USING || s->op == T_AWAIT_USING);
        u32 vs = allocLocal(s->str, cap, isConst, true, true);
        if (cap)
          emit(BcOp::AllocUpval, vs);
        vref = {cap ? VarKind::Cell : VarKind::Local, vs};
      } else if (s->op != 0 && fc->isGlobal && !hasAnyWith()) {
        vref = {VarKind::Global, rt.internScopeGlobal(s->str)};
      } else
        vref = resolveRef(s->str);
    }
    u32 hdr = curPc();
    u32 jf = ~0u, jIterDone = ~0u, stepDone = ~0u, jGone = ~0u;
    if (isOf) {
      // Support both fast indexed containers (lenS >= 0) AND lazy [Symbol.iterator] (lenS < 0)!
      const auto jmpUnlessBelow = [&](double n) {
        emit(BcOp::LoadLocal, lenS);
        emitNum(n);
        emit(BcOp::BinOp, B_LT);
        return emit(BcOp::JmpFalse);
      };
      const u32 jIdxPath = jmpUnlessBelow(0.0), stepS = allocLocal(), jProtocol = jmpUnlessBelow(-1.0);
      // Built-in iterator
      emit(BcOp::LoadLocal, iterS);
      emit(BcOp::GetIter, kIterStep);
      emit(BcOp::StoreLocal, stepS);
      emitVal(JS_RET_SENTINEL);
      emit(BcOp::BinOp, B_SEQ);
      const u32 jStepDone = emit(BcOp::JmpTrue);
      emit(BcOp::LoadLocal, stepS);
      const u32 jBindStep = emit(BcOp::Jmp);
      // Iterator protocol path
      patch(jProtocol, curPc());
      emitIterNext(iterS, nextS);
      emit(BcOp::CallMethod, addCallIC(), 0);
      emit(BcOp::StoreLocal, stepS);
      emitIterDone();
      jIterDone = emit(BcOp::JmpTrue);
      emit(BcOp::LoadLocal, stepS);
      emit(BcOp::GetProp, addPropIC(rt.propValue));
      emit(BcOp::LoadLocal, iterS);
      emit(BcOp::IterTrack, kIterOpen);  // an error of the getter does not close it
      u32 jBind = emit(BcOp::Jmp);
      // Fast indexed path, the body can change the length
      patch(jIdxPath, curPc());
      emit(BcOp::LoadLocal, idxS);
      emit(BcOp::LoadLocal, iterS);
      emit(BcOp::IterLen);
      emit(BcOp::StoreLocal, lenS);
      emit(BcOp::BinOp, B_LT);
      jf = emit(BcOp::JmpFalse);
      emit(BcOp::LoadLocal, iterS);
      emit(BcOp::LoadLocal, idxS);
      emit(BcOp::GetElem, addElemIC());
      emit(BcOp::LoadLocal, idxS);
      emitNum(1.0);
      emit(BcOp::BinOp, B_ADD);
      emit(BcOp::StoreLocal, idxS);
      emit(BcOp::Pop);
      patch(jBind, curPc());
      patch(jBindStep, curPc());
      stepDone = jStepDone;
    } else {
      emit(BcOp::LoadLocal, idxS);
      emit(BcOp::LoadLocal, lenS);
      emit(BcOp::BinOp, B_LT);
      jf = emit(BcOp::JmpFalse);
      emit(BcOp::LoadLocal, iterS);
      emit(BcOp::LoadLocal, idxS);
      emit(BcOp::GetElem, addElemIC());
      emit(BcOp::LoadLocal, idxS);
      emitNum(1.0);
      emit(BcOp::BinOp, B_ADD);
      emit(BcOp::StoreLocal, idxS);
      emit(BcOp::Pop);
      emit(BcOp::StoreLocal, keyS);
      emit(BcOp::LoadLocal, objS);
      emit(BcOp::BinOp, B_FORIN);
      jGone = emit(BcOp::JmpFalse);
      emit(BcOp::LoadLocal, keyS);
    }
    bool isUsingFor = isOf && (s->op == T_USING || s->op == T_AWAIT_USING);
    bool isAsyncUsingFor = isOf && (s->op == T_AWAIT_USING);
    u32 dispSlot = UINT32_MAX, pt = ~0u;
    size_t breakFinD = fc->activeFinallies.size();
    if (isOf)
      addCleanup(CleanupItem{nullptr, UINT32_MAX, false, iterS, lenS});
    fc->loops.push_back(LoopCtx{false, false, fc->tryDepth, breakFinD, std::move(lbls), {}, {}, fc->activeFinallies.size()});
    if (isUsingFor) {
      fc->proto->hasTry = true;
      u32 valTmp = allocLocal();
      emit(BcOp::StoreLocal, valTmp);
      emit(BcOp::Pop);
      dispSlot = allocLocal();
      emit(BcOp::LoadGlobal, rt.internGlobal(isAsyncUsingFor ? "AsyncDisposableStack" : "DisposableStack"));
      emit(BcOp::Construct, addCallIC(), 0);
      emit(BcOp::StoreLocal, dispSlot);
      emit(BcOp::Pop);
      addCleanup(CleanupItem{nullptr, dispSlot, isAsyncUsingFor});
      pt = emit(BcOp::PushTry, 0, 1u);
      fc->tryDepth++;
      emit(BcOp::LoadLocal, dispSlot);
      emit(BcOp::Dup);
      emit(BcOp::GetProp, addPropIC(rt.internProp("use")));
      emit(BcOp::LoadLocal, valTmp);
      emit(BcOp::CallMethod, addCallIC(), 1);
    }
    if (s->c) {
      if (s->op != 0 && s->op != T_VAR)
        forEachPatName(s->c, [&](const std::string& nm) {
          auto it = fc->scopes.back().find(nm);
          if (it != fc->scopes.back().end() && fc->localCaptured[it->second])
            emit(BcOp::AllocUpval, it->second);
        });
      compilePatBind(s->c, s->op != 0, s->op);
    } else {
      if (s->op != 0 && s->op != T_VAR && vref.kind == VarKind::Cell)
        emit(BcOp::AllocUpval, vref.idx);
      if (s->op != 0 && vref.kind != VarKind::With)
        emitStoreVar(vref);
      else
        emitAssignVar(vref);
      emit(BcOp::Pop);
    }
    u32 forOfBodyPc = curPc();
    compileStmt(s->b);
    u32 forOfStepPc = curPc();
    if (isUsingFor) {
      fc->tryDepth--;
      emit(BcOp::PopTry);
      fc->activeFinallies.pop_back();
      u32 jNorm = emit(BcOp::Jmp);
      patch(pt, curPc());
      u32 errTmp = allocLocal();
      emit(BcOp::GetThrown);
      emit(BcOp::StoreLocal, errTmp);
      emit(BcOp::Pop);
      emitDisposeSlotWithErr(dispSlot, isAsyncUsingFor, errTmp);
      patch(jNorm, curPc());
      emitDisposeSlot(dispSlot, isAsyncUsingFor);
    }
    u32 contPc = curPc();
    if (isOf) {
      emit(BcOp::LoadLocal, lenS);
      emitNum(-1.0);
      emit(BcOp::BinOp, B_SEQ);
      u32 jNoPop = emit(BcOp::JmpFalse);
      emit(BcOp::LoadLocal, iterS);
      emit(BcOp::IterTrack, kIterLeave);
      patch(jNoPop, curPc());
    }
    emit(BcOp::Jmp, hdr);
    u32 endPc = curPc();
    patch(jf, endPc);
    if (isOf) {
      patch(jIterDone, endPc);
      patch(stepDone, endPc);
    }
    if (!isOf)
      patch(jGone, contPc);
    bool noBreakCont = fc->loops.back().breaks.empty() && fc->loops.back().conts.empty();
    for (u32 p : fc->loops.back().breaks)
      patch(p, endPc);
    for (u32 p : fc->loops.back().conts)
      patch(p, contPc);
    fc->loops.pop_back();
    if (isOf)
      fc->activeFinallies.pop_back();
    if (isOf && !isUsingFor && !s->c && vref.kind == VarKind::Local && noBreakCont)
      fc->proto->loops.push_back(ForLoopHint{hdr, forOfBodyPc, forOfStepPc, endPc, idxS, lenS, UINT32_MAX,
                                             false, 1, 0.0, true, iterS, vref.idx});
    fc->scopes.pop_back();
    return;
  }
  case AstKind::Switch: {
    auto lbls = std::move(fc->pendingLabels);
    fc->pendingLabels.clear();
    // Emit O(1) dense integer SwitchTable (-> RIR Op::Switch jump table!) when all cases are dense i32 constants
    auto constI32Case = [](const Ast* e, i32& out) -> bool {
      if (!e)
        return false;
      double d = 0.0;
      if (e->kind == AstKind::Num)
        d = e->num;
      else if (e->kind == AstKind::Unary && e->op == '-' && e->a && e->a->kind == AstKind::Num)
        d = -e->a->num;
      else
        return false;
      if (!std::isfinite(d) || d < -2147483648.0 || d > 2147483647.0)
        return false;
      i32 iv = (i32)d;
      if ((double)iv != d)
        return false;
      out = iv;
      return true;
    };
    int defIdx = -1;
    bool allConstI32 = true;
    bool allConstChar = true;
    u32 nCases = 0;
    i32 minV = INT32_MAX, maxV = INT32_MIN;
    OnFrame<std::vector<i32>> caseVals(&rt, s->list.size(), 0);
    OnFrame<std::unordered_set<i32>> seenVals(&rt);
    for (size_t i = 0; i < s->list.size(); i++) {
      if (s->list[i]->flag) {
        defIdx = (int)i;
      } else {
        i32 cv = 0;
        if (!constI32Case(s->list[i]->a, cv) || !seenVals.insert(cv).second) {
          allConstI32 = false;
          break;
        }
        caseVals[i] = cv;
        nCases++;
        if (cv < minV)
          minV = cv;
        if (cv > maxV)
          maxV = cv;
      }
    }
    if (!allConstI32) {
      defIdx = -1;
      nCases = 0;
      minV = INT32_MAX;
      maxV = INT32_MIN;
      seenVals.clear();
      for (size_t i = 0; i < s->list.size(); i++) {
        if (s->list[i]->flag) {
          defIdx = (int)i;
        } else {
          const Ast* ce = s->list[i]->a;
          if (!ce || ce->kind != AstKind::Str || ce->str.size() != 1 || (uint8_t)ce->str[0] >= 128u) {
            allConstChar = false;
            break;
          }
          i32 cv = (i32)(uint8_t)ce->str[0];
          if (!seenVals.insert(cv).second) {
            allConstChar = false;
            break;
          }
          caseVals[i] = cv;
          nCases++;
          if (cv < minV)
            minV = cv;
          if (cv > maxV)
            maxV = cv;
        }
      }
    } else {
      allConstChar = false;
    }
    auto hoistSwitchDecls = [&]() -> bool {
      OnFrame<Ast> synthBlk(&rt);
      synthBlk.kind = AstKind::Block;
      bool hasAny = false;
      for (const Ast* cs : s->list) {
        for (const Ast* st : cs->list) {
          synthBlk.list.add(mem, const_cast<Ast*>(st));
          if (st && ((st->kind == AstKind::VarDecl && st->op != T_VAR) ||
                     (st->kind == AstKind::Class && !st->str.empty()) ||
                     (st->kind == AstKind::Func && !st->str.empty())))
            hasAny = true;
        }
      }
      if (!hasAny)
        return false;
      validateBlockEarlyErrors(&synthBlk);
      auto preDeclLex = [&](const std::string& nm, bool isConst) {
        if (nm.empty() || fc->scopes.back().count(nm))
          return;
        bool cap = shouldBox(nm);
        u32 slot = allocLocal(nm, cap, isConst, true, false);
        if (cap) {
          emit(BcOp::AllocUpval, slot);
          emitVal(JS_TDZ);
          emit(BcOp::StoreCell, slot);
          emit(BcOp::Pop);
        } else {
          emitVal(JS_TDZ);
          emit(BcOp::StoreLocal, slot);
          emit(BcOp::Pop);
        }
      };
      for (const Ast* st : synthBlk.list) {
        if (!st)
          continue;
        if (st->kind == AstKind::Class && !st->str.empty()) {
          preDeclLex(st->str, false);
        } else if (st->kind == AstKind::VarDecl && st->op != T_VAR) {
          bool isConst = (st->op == T_CONST || st->op == T_USING || st->op == T_AWAIT_USING);
          for (const auto& vi : st->vars())
            if (vi.pat)
              forEachPatName(vi.pat, [&](const std::string& nm) { preDeclLex(nm, isConst); });
            else if (!vi.name.empty())
              preDeclLex(vi.name, isConst);
        } else if (st->kind == AstKind::Func && !st->str.empty()) {
          declareFn(st->str);
        }
      }
      for (const Ast* st : synthBlk.list) {
        if (st && st->kind == AstKind::Func && !st->str.empty()) {
          compileFuncExpr(st);
          emitStoreVar(resolveVar(st->str));
          emit(BcOp::Pop);
        }
      }
      return true;
    };
    i64 span = ((allConstI32 || allConstChar) && nCases >= 4) ? ((i64)maxV - (i64)minV + 1) : -1;
    bool denseSwitch = (allConstI32 && nCases >= 4 && span > 0 && span <= 2048 && span <= (i64)nCases * 4 + 16) ||
                       (allConstChar && nCases >= 4 && span > 0 && span <= 128);
    if (denseSwitch) {
      bool hasSwDecls = false;
      for (const Ast* cs : s->list)
        for (const Ast* st : cs->list)
          if (st && ((st->kind == AstKind::VarDecl && st->op != T_VAR) ||
                     (st->kind == AstKind::Class && !st->str.empty()) ||
                     (st->kind == AstKind::Func && !st->str.empty())))
            hasSwDecls = true;
      if (hasSwDecls) {
        u32 disc = allocLocal();
        compileExpr(s->a);
        emit(BcOp::StoreLocal, disc);
        emit(BcOp::Pop);
        pushScope(s);
        hoistSwitchDecls();
        emit(BcOp::LoadLocal, disc);
      } else {
        compileExpr(s->a);
        pushScope(s);
      }
      u32 swIdx = (u32)fc->proto->switches.size();
      fc->proto->switches.emplace_back();
      fc->proto->switches[swIdx].minVal = minV;
      fc->proto->switches[swIdx].isCharSwitch = allConstChar;
      fc->proto->switches[swIdx].targets.assign((size_t)span, UINT32_MAX);
      emit(BcOp::Switch, swIdx);
      fc->loops.push_back(LoopCtx{true, false, fc->tryDepth, fc->activeFinallies.size(), std::move(lbls), {}, {}});
      for (size_t i = 0; i < s->list.size(); i++) {
        u32 cpc = curPc();
        if ((int)i == defIdx)
          fc->proto->switches[swIdx].defPc = cpc;
        else
          fc->proto->switches[swIdx].targets[(size_t)((i64)caseVals[i] - (i64)minV)] = cpc;
        if (hasSwDecls && !fc->scopes.empty()) {
          for (const auto& kv : fc->scopes.back())
            if (kv.second < fc->localIsLexical.size() && fc->localIsLexical[kv.second])
              fc->localInitDone[kv.second] = false;
        }
        for (const Ast* st : s->list[i]->list)
          if (!(hasSwDecls && st && st->kind == AstKind::Func && !st->str.empty()))
            compileStmt(st);
          else
            emitBlockFnVar(st);
      }
      u32 endPc = curPc();
      SwitchTable& sw = fc->proto->switches[swIdx];
      if (defIdx < 0)
        sw.defPc = endPc;
      OnFrame<std::unordered_set<u32>> ut(&rt);
      ut.insert(sw.defPc);
      sw.uniqueTargets.push_back(sw.defPc);
      for (u32& t : sw.targets) {
        if (t == UINT32_MAX)
          t = sw.defPc;
        if (ut.insert(t).second)
          sw.uniqueTargets.push_back(t);
      }
      for (u32 p : fc->loops.back().breaks)
        patch(p, endPc);
      fc->loops.pop_back();
      fc->scopes.pop_back();
      return;
    }
    u32 disc = allocLocal();
    // Of `switch (typeof x)` x is kept: each case is then a test of its tag
    const bool ofType = s->a->kind == AstKind::Unary && s->a->op == T_TYPEOF;
    if (ofType)
      compileTypeofArg(s->a->a);
    else
      compileExpr(s->a);
    emit(BcOp::StoreLocal, disc);
    emit(BcOp::Pop);
    pushScope(s);
    bool hoistedSwFns = hoistSwitchDecls();
    OnFrame<std::vector<u32>> caseJmps(&rt, s->list.size(), ~0u);
    defIdx = -1;
    for (size_t i = 0; i < s->list.size(); i++) {
      if (s->list[i]->flag)
        defIdx = (int)i;
      else {
        emit(BcOp::LoadLocal, disc);
        if (ofType)
          emit(BcOp::UnOp, U_TYPEOF);
        compileExpr(s->list[i]->a);
        emit(BcOp::BinOp, B_SEQ);
        caseJmps[i] = emit(BcOp::JmpTrue);
      }
    }
    u32 defJmp = emit(BcOp::Jmp);
    fc->loops.push_back(LoopCtx{true, false, fc->tryDepth, fc->activeFinallies.size(), std::move(lbls), {}, {}});
    for (size_t i = 0; i < s->list.size(); i++) {
      if ((int)i == defIdx)
        patch(defJmp, curPc());
      else
        patch(caseJmps[i], curPc());
      if (hoistedSwFns && !fc->scopes.empty()) {
        for (const auto& kv : fc->scopes.back())
          if (kv.second < fc->localIsLexical.size() && fc->localIsLexical[kv.second])
            fc->localInitDone[kv.second] = false;
      }
      for (const Ast* st : s->list[i]->list)
        if (!(hoistedSwFns && st && st->kind == AstKind::Func && !st->str.empty()))
          compileStmt(st);
        else
          emitBlockFnVar(st);
    }
    u32 endPc = curPc();
    if (defIdx < 0)
      patch(defJmp, endPc);
    for (u32 p : fc->loops.back().breaks)
      patch(p, endPc);
    fc->loops.pop_back();
    fc->scopes.pop_back();
    return;
  }
  case AstKind::Break: {
    for (int i = (int)fc->loops.size() - 1; i >= 0; i--) {
      const LoopCtx& lc = fc->loops[(size_t)i];
      bool match = s->str.empty() ? !lc.isBlock
                                  : (std::find(lc.labels.begin(), lc.labels.end(), s->str) != lc.labels.end());
      if (match) {
        emitExit({Exit::Break, (size_t)i});
        return;
      }
    }
    rt.throwSyntaxError(s->str.empty() ? "Illegal break statement" : ("Undefined label '" + s->str.s() + "'"));
  }
  case AstKind::Continue: {
    for (int i = (int)fc->loops.size() - 1; i >= 0; i--) {
      const LoopCtx& lc = fc->loops[(size_t)i];
      bool match = !lc.isSwitch && !lc.isBlock &&
                   (s->str.empty() || std::find(lc.labels.begin(), lc.labels.end(), s->str) != lc.labels.end());
      if (match) {
        emitExit({Exit::Continue, (size_t)i});
        return;
      }
    }
    rt.throwSyntaxError(s->str.empty() ? "Illegal continue statement" : ("Undefined label '" + s->str.s() + "'"));
  }
  case AstKind::Try: {
    fc->proto->hasTry = true;
    const bool hasCatch = s->b != nullptr, hasFin = s->c != nullptr;
    // return() of a generator passes by a catch: there the `finally` has a handler of its own from the start
    const bool finAround = hasCatch && hasFin && fc->proto->isGen;
    OnFrame<Finally> fin(&rt);
    u32 ptFin = ~0u;
    const auto enterFin = [&] {
      ptFin = emit(BcOp::PushTry, 0, 1u);
      fc->tryDepth++;
    };
    const auto leaveTry = [&] {
      fc->tryDepth--;
      emit(BcOp::PopTry);
    };
    if (hasFin) {
      fin.way = allocLocal();
      fin.val = allocLocal();
      CleanupItem item;
      item.fin = &fin;
      addCleanup(item);
      if (!hasCatch || finAround)
        enterFin();
    }
    u32 pt = ~0u;
    if (hasCatch) {
      pt = emit(BcOp::PushTry);
      fc->tryDepth++;
    }
    compileStmt(s->a);
    if (hasCatch) {
      leaveTry();
      const u32 jAfterTry = emit(BcOp::Jmp);
      patch(pt, curPc());
      if (hasFin && !finAround)
        enterFin();
      clearResult();
      pushScope(s);
      OnFrame<std::unordered_set<std::string>> catchNames(&rt);
      if (s->d) {
        forEachPatName(s->d, [&](const std::string& nm) {
          if (fc->proto->isStrict && isStrictBadIdent(nm))
            rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
          if (!catchNames.insert(nm).second)
            rt.throwSyntaxError("Duplicate parameter name not allowed in this context");
        });
        emit(BcOp::GetThrown);
        compilePatBind(s->d, true, T_LET);
      } else if (!s->str.empty()) {
        if (fc->proto->isStrict && isStrictBadIdent(s->str))
          rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
        catchNames.insert(s->str);
        bool cap = shouldBox(s->str);
        u32 cs = allocLocal(s->str, cap);
        if (cap)
          emit(BcOp::AllocUpval, cs);
        emit(BcOp::GetThrown);
        emit(cap ? BcOp::StoreCell : BcOp::StoreLocal, cs);
        emit(BcOp::Pop);
      } else {
        emit(BcOp::GetThrown);  // the runtime lets go of it
        emit(BcOp::Pop);
      }
      if (!catchNames.empty() && s->b && s->b->kind == AstKind::Block) {
        validateBlockEarlyErrors(s->b, &catchNames);
        if (s->d) {
          OnFrame<std::vector<std::string>> cvars(&rt);
          hoistVarDecls(s->b, cvars, 0, false);
          for (const auto& vn : cvars)
            if (catchNames.count(vn))
              rt.throwSyntaxError("Identifier '" + vn + "' has already been declared");
        }
      }
      compileStmt(s->b);
      fc->scopes.pop_back();
      if (hasFin && !finAround)
        leaveTry();
      patch(jAfterTry, curPc());
    }
    if (!hasFin)
      return;
    if (!hasCatch || finAround)
      leaveTry();
    fc->activeFinallies.pop_back();
    emitWay(fin.way, 0);
    fin.jumps.push_back(emit(BcOp::Jmp));
    patch(ptFin, curPc());
    emit(BcOp::GetThrown);
    emit(BcOp::StoreLocal, fin.val);
    emit(BcOp::Pop);
    emitWay(fin.way, 1);
    for (u32 j : fin.jumps)
      patch(j, curPc());
    compileFinally(s->c);
    emit(BcOp::LoadLocal, fin.way);
    const u32 jEnd = emit(BcOp::JmpFalse);
    for (size_t i = 0; i < fin.exits.size(); i++) {
      emit(BcOp::LoadLocal, fin.way);
      emitNum(2.0 + (double)i);
      emit(BcOp::BinOp, B_SEQ);
      const u32 jNext = emit(BcOp::JmpFalse);
      emitExit(fin.exits[i], fin.val);
      patch(jNext, curPc());
    }
    emit(BcOp::LoadLocal, fin.val);
    emit(BcOp::Throw, 1);  // passes it on
    patch(jEnd, curPc());
    return;
  }
  default: break;
  }
}

u32 Compiler::tokToBinSub(int k) {
  switch (k) {
  case '+':
  case T_PLUSEQ: return B_ADD;
  case '-':
  case T_MINUSEQ: return B_SUB;
  case '*':
  case T_STAREQ: return B_MUL;
  case '/':
  case T_SLASHEQ: return B_DIV;
  case '%':
  case T_MODEQ: return B_MOD;
  case T_POW:
  case T_POWEQ: return B_POW;
  case '|':
  case T_OREQ: return B_OR;
  case '^':
  case T_XOREQ: return B_XOR;
  case '&':
  case T_ANDEQ: return B_AND;
  case T_SHL:
  case T_SHLEQ: return B_SHL;
  case T_SHR:
  case T_SHREQ: return B_SHR;
  case T_USHR:
  case T_USHREQ: return B_USHR;
  case T_EQ: return B_EQ;
  case T_NE: return B_NE;
  case T_SEQ: return B_SEQ;
  case T_SNE: return B_SNE;
  case '<': return B_LT;
  case T_LE: return B_LE;
  case '>': return B_GT;
  case T_GE: return B_GE;
  case T_INSTANCEOF: return B_INSTANCEOF;
  case T_IN: return B_IN;
  default: return B_ADD;
  }
}

// The object of a member that is deleted; a chain that ends early gives true
std::vector<u32> Compiler::compileDelBase(const Ast* member) {
  OnFrame<std::vector<u32>> shortJmps(&rt);
  if (goesOnIn(member->a))
    compileOptNode(member->a, shortJmps);
  else
    compileExpr(member->a);
  if (member->flag) {
    emit(BcOp::Dup);
    const u32 jOk = emit(BcOp::JmpNotNullish);
    emit(BcOp::Pop);
    shortJmps.push_back(emit(BcOp::Jmp));
    patch(jOk, curPc());
  }
  return shortJmps;
}

void Compiler::compileOptNode(const Ast* e, std::vector<u32>& shortJmps) {
  rt.checkStack();
  if (!e) {
    emitVal(JS_UNDEF);
    return;
  }
  const PlaceScope place(this, e->pos);
  auto checkOpt = [&]() {
    emit(BcOp::Dup);
    u32 jOk = emit(BcOp::JmpNotNullish);
    emit(BcOp::Pop);
    shortJmps.push_back(emit(BcOp::Jmp));
    patch(jOk, curPc());
  };
  if (e->kind == AstKind::Member) {
    if (goesOnIn(e->a))
      compileOptNode(e->a, shortJmps);
    else
      compileExpr(e->a);
    if (e->flag)
      checkOpt();
    emitGetMember(memberRef(e));
    return;
  }
  if (e->kind == AstKind::Index) {
    if (goesOnIn(e->a))
      compileOptNode(e->a, shortJmps);
    else
      compileExpr(e->a);
    if (e->flag)
      checkOpt();
    compileExpr(e->b);
    emit(BcOp::GetElem, addElemIC());
    return;
  }
  if (e->kind == AstKind::Call) {
    bool sp = hasSpread(e->list);
    const bool sup = e->a->a && e->a->a->kind == AstKind::Super;
    if (e->a->kind == AstKind::Member) {
      if (sup)
        emitSuperMethod(e->a);
      else if (goesOnIn(e->a->a))
        compileOptNode(e->a->a, shortJmps);
      else
        compileExpr(e->a->a);
      if (e->a->flag)
        checkOpt();
      if (!sup) {
        emit(BcOp::Dup);
        emitGetMember(memberRef(e->a));
      }
      if (e->flag) {
        emit(BcOp::Dup);
        u32 jOk = emit(BcOp::JmpNotNullish);
        emit(BcOp::Pop);
        emit(BcOp::Pop);
        shortJmps.push_back(emit(BcOp::Jmp));
        patch(jOk, curPc());
      }
      if (sp) {
        emit(BcOp::Swap);
        compileSpreadArray(e->list, true);
        emit(BcOp::CallSpread, 1, addCallIC(e));
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::CallMethod, addCallIC(e), (u32)e->list.size());
      }
      return;
    }
    if (e->a->kind == AstKind::Index) {
      if (sup)
        emitSuperMethod(e->a);
      else if (goesOnIn(e->a->a))
        compileOptNode(e->a->a, shortJmps);
      else
        compileExpr(e->a->a);
      if (e->a->flag)
        checkOpt();
      if (!sup) {
        emit(BcOp::Dup);
        compileExpr(e->a->b);
        emit(BcOp::GetElem, addElemIC());
      }
      if (e->flag) {
        emit(BcOp::Dup);
        u32 jOk = emit(BcOp::JmpNotNullish);
        emit(BcOp::Pop);
        emit(BcOp::Pop);
        shortJmps.push_back(emit(BcOp::Jmp));
        patch(jOk, curPc());
      }
      if (sp) {
        emit(BcOp::Swap);
        compileSpreadArray(e->list, true);
        emit(BcOp::CallSpread, 1, addCallIC(e));
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::CallMethod, addCallIC(e), (u32)e->list.size());
      }
      return;
    }
    if (e->a->kind == AstKind::Ident && nameGivesThis(e->a->str)) {
      emitLoadCallee(resolveRef(e->a->str));
      if (e->flag) {
        emit(BcOp::Dup);
        u32 jOk = emit(BcOp::JmpNotNullish);
        emit(BcOp::Pop);
        emit(BcOp::Pop);
        shortJmps.push_back(emit(BcOp::Jmp));
        patch(jOk, curPc());
      }
      if (sp) {
        emit(BcOp::Swap);
        compileSpreadArray(e->list, true);
        emit(BcOp::CallSpread, 1, addCallIC(e));
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::CallMethod, addCallIC(e), (u32)e->list.size());
      }
      return;
    }
    if (goesOnIn(e->a))
      compileOptNode(e->a, shortJmps);
    else
      compileExpr(e->a);
    if (e->flag)
      checkOpt();
    if (sp) {
      emitVal(JS_UNDEF);
      compileSpreadArray(e->list, true);
      emit(BcOp::CallSpread, 0, addCallIC(e));
    } else {
      for (const Ast* a : e->list)
        compileExpr(a);
      emit(BcOp::CallVal, addCallIC(e), (u32)e->list.size());
    }
    return;
  }
  compileExpr(e);
}

// An array of the items with spreads among them. `forCall`: it is only read, and can be what the program spreads
[[gnu::noinline, gnu::cold]] void Compiler::compileSpreadArray(const AstVec<Ast*>& items, bool forCall) {
  if (items.size() == 1 && items[0] && items[0]->kind == AstKind::Spread && items[0]->flag)
    return compileExpr(items[0]->a);
  size_t n = 0;
  while (n < items.size() && items[n] && items[n]->kind != AstKind::Spread)
    compileExpr(items[n++]);
  if (forCall && items.size() == 1)
    emitVal(JS_UNDEF);
  else
    emit(BcOp::NewArr, (u32)n);
  for (; n < items.size(); n++) {
    const Ast* it = items[n];
    if (!it || it->kind == AstKind::Spread) {
      if (it)
        compileExpr(it->a);
      else
        emitVal(JS_UNDEF);
      emitVal(it ? JS_FALSE : JS_TRUE);
      emit(BcOp::CallSpread, SPREAD_ITEMS);
    } else {
      emit(BcOp::Dup);
      compileExpr(it);
      emit(BcOp::ArrPush);
      emit(BcOp::Pop);
    }
  }
}

[[gnu::noinline, gnu::cold]] void Compiler::compileExpr(const Ast* e) {
  rt.checkStack();
  if (!e) {
    emitVal(JS_UNDEF);
    return;
  }
  const PlaceScope place(this, e->pos);
  switch (e->kind) {
  case AstKind::Num: emitNum(e->num); return;
  case AstKind::BigInt: {
    rt.markHasBigInt();
    emitVal(rt.newBigInt(VmBigInt::fromStr(e->str, 0), true));
    return;
  }
  case AstKind::Await:
    compileExpr(e->a);
    emit(BcOp::Await);
    return;
  case AstKind::Yield:
    if (!e->flag) {
      if (e->a)
        compileExpr(e->a);
      else
        emitVal(JS_UNDEF);
      if (fc->proto->isAsync)
        emit(BcOp::Await);
      emit(BcOp::Yield);
    } else {
      // yield* iterable (sync or async)
      bool isAG = fc->proto->isAsync;
      u32 itS = allocLocal(), sentS = allocLocal(), stepS = allocLocal();
      compileExpr(e->a);
      emit(BcOp::GetIter, isAG ? 1u : 0u);
      emit(BcOp::StoreLocal, itS);
      emit(BcOp::Pop);
      const u32 nextS = allocLocal();
      emitReadNext(itS, nextS);
      emitVal(JS_UNDEF);
      emit(BcOp::StoreLocal, sentS);
      emit(BcOp::Pop);
      u32 hdr = curPc();
      emitIterNext(itS, nextS);
      emit(BcOp::LoadLocal, sentS);
      emit(BcOp::CallMethod, addCallIC(), 1);
      if (isAG)
        emit(BcOp::Await);
      const u32 gotStep = curPc();
      emit(BcOp::StoreLocal, stepS);
      emitIterDone();
      u32 jDone = emit(BcOp::JmpTrue);
      const u32 pass = curPc();
      emit(BcOp::LoadLocal, stepS);
      emit(BcOp::GetProp, addPropIC(rt.propValue));
      const u32 y = emit(BcOp::Yield);
      emit(BcOp::StoreLocal, sentS);
      emit(BcOp::Pop);
      emit(BcOp::Jmp, hdr);
      patch(y, curPc());
      emitDelegate(itS, sentS, stepS, gotStep, pass, isAG);
      patch(jDone, curPc());
      emit(BcOp::LoadLocal, stepS);
      emit(BcOp::GetProp, addPropIC(rt.propValue));
    }
    return;
  case AstKind::Str: emitVal(fromPtr(TAG_STR, rt.internLitStr(e->str, e->str.n->hash))); return;
  case AstKind::Regex: {
    u32 idx = (u32)fc->proto->regexLits.size();
    fc->proto->regexLits.push_back({e->str, e->str2()});
    emit(BcOp::NewRegex, idx);
    return;
  }
  case AstKind::Bool: emitVal(e->flag ? JS_TRUE : JS_FALSE); return;
  case AstKind::Null: emitVal(JS_NULL); return;
  case AstKind::Undef: emitVal(JS_UNDEF); return;
  case AstKind::This:
    emitLoadThis();
    return;
  case AstKind::Super:
    emitSuperProp(kSuperRef);
    return;
  case AstKind::NewTarget:
    if (fc->isGlobal)
      emitVal(JS_UNDEF);
    else
      emitLoadVar(resolveVar("<new.target>"));
    return;
  case AstKind::DynImport:
    if (e->b) {
      emitVal(fromPtr(TAG_FUNC, rt.newClosure(nullptr, natImportWith)));
      compileExpr(e->a);
      compileExpr(e->b);
      emitNum(fc->proto->referrer);
      emit(BcOp::CallVal, addCallIC(), 3);
      return;
    }
    compileExpr(e->a);
    emit(BcOp::DynImport, fc->proto->referrer);
    return;
  case AstKind::Ident:
    if (hasAnyWith()) {
      if (const VarRef r = resolveRef(e->str); r.kind == VarKind::With) {
        emitLoadVar(r);
        return;
      }
    }
    if (const FnCtx::LiveImportRef* li = findLiveImport(e->str)) {
      emitLoadLiveImport(*li);
      return;
    }
    {
      VarRef vr = resolveVar(e->str);
      if (e->str == "undefined" && vr.kind == VarKind::Global)
        emitVal(JS_UNDEF);
      else
        emitLoadVar(vr);
    }
    return;
  case AstKind::PrivIdent:
    rt.throwSyntaxError("Private field '" + e->str.s() + "' cannot be used as a standalone expression");
  case AstKind::TaggedTemplate: {
    // Build cached frozen template strings array with frozen .raw property (ES6 §12.2.9.3)
    u32 nStr = (u32)e->strList().size();
    JSVal parts[2] = {JS_UNDEF, JS_UNDEF};  // until it is a constant of the function
    GcFrame gf{rt.gcTop, parts, 2};
    rt.gcTop = &gf;
    JSArray* cooked = rt.newArray(nStr);
    parts[0] = fromPtr(TAG_ARR, cooked);
    JSArray* raw = rt.newArray(nStr);
    parts[1] = fromPtr(TAG_ARR, raw);
    for (u32 i = 0; i < nStr; i++) {
      cooked->data[i] = e->ext->notCooked[i] ? JS_UNDEF : fromPtr(TAG_STR, rt.newString(e->strList()[i], true));
      raw->data[i] = fromPtr(TAG_STR, rt.newString(i < e->rawList().size() ? e->rawList()[i] : e->strList()[i], true));
    }
    raw->flags |= ARR_FROZEN | ARR_SEALED;
    JSVal cookedV = fromPtr(TAG_ARR, cooked);
    rt.setProp(cookedV, rt.internProp("raw"), fromPtr(TAG_ARR, raw));
    if ((cooked->flags & ARR_HAS_PROPS) && cooked->propsObj) {
      PropMeta hidden;
      hidden.enumerable = false;
      rt.setPropMeta(cooked->propsObj, rt.internProp("raw"), hidden);
      rt.setObjSlowFlags(cooked->propsObj, OBJ_FROZEN | OBJ_SEALED);
    }
    cooked->flags |= ARR_FROZEN | ARR_SEALED;

    bool isMethod = (e->a->kind == AstKind::Member || e->a->kind == AstKind::Index);
    if (e->a->kind == AstKind::Member) {
      if (e->a->a->kind == AstKind::Super) {
        emitSuperMethod(e->a);
      } else {
        compileExpr(e->a->a);
        emit(BcOp::Dup);
        emitGetMember(memberRef(e->a));
      }
    } else if (e->a->kind == AstKind::Index) {
      if (e->a->a->kind == AstKind::Super) {
        emitSuperMethod(e->a);
      } else {
        compileExpr(e->a->a);
        emit(BcOp::Dup);
        compileExpr(e->a->b);
        emit(BcOp::GetElem, addElemIC());
      }
    } else if (e->a->kind == AstKind::Ident && nameGivesThis(e->a->str)) {
      emitLoadCallee(resolveRef(e->a->str));
      isMethod = true;
    } else {
      compileExpr(e->a);
    }
    emitVal(cookedV);
    rt.gcTop = gf.prev;
    for (const Ast* ex : e->list)
      compileExpr(ex);
    emit(isMethod ? BcOp::CallMethod : BcOp::CallVal, addCallIC(), 1u + (u32)e->list.size());
    return;
  }
  case AstKind::Template: {
    u32 parts = 0;
    for (size_t i = 0; i < e->strList().size(); i++) {
      if (!e->strList()[i].empty()) {
        emitVal(fromPtr(TAG_STR, rt.newString(e->strList()[i], true)));
        parts++;
      }
      if (i < e->list.size()) {
        compileExpr(e->list[i]);
        parts++;
      }
    }
    if (parts == 0)
      emitVal(fromPtr(TAG_STR, rt.newString("", true)));
    else if (parts == 1)
      emit(BcOp::ToStr);
    else
      emit(BcOp::Concat, parts);
    return;
  }
  case AstKind::ArrLit:
    if (hasSpread(e->list))
      compileSpreadArray(e->list);
    else {
      bool anyElision = false;
      for (const Ast* it : e->list)
        if (it)
          compileExpr(it);
        else {
          anyElision = true;
          emitVal(JS_UNDEF);
        }
      emit(BcOp::NewArr, (u32)e->list.size());
      if (anyElision) {
        for (u32 i = 0; i < (u32)e->list.size(); i++) {
          if (!e->list[i]) {
            emit(BcOp::Dup);
            emitNum((double)i);
            emit(BcOp::DelElem, 0);
            emit(BcOp::Pop);
          }
        }
      }
    }
    return;
  case AstKind::ObjLit: {
    bool anyDyn = false, seenProto = false;
    for (const auto& p : e->props()) {
      if (p.val && p.val->kind == AstKind::AssignPat)
        rt.throwSyntaxError("Invalid shorthand property initializer");
      if (!p.keyExpr && !p.isSpread && p.accKind == 0 && !p.isMethod && !p.isShorthand && p.key == "__proto__") {
        if (seenProto)
          rt.throwSyntaxError("Duplicate __proto__ fields are not allowed in object literals");
        seenProto = true;
      }
      if (p.keyExpr || p.isSpread || p.accKind != 0 || (p.isMethod ? needsHome(p.val) : !p.isShorthand && p.key == "__proto__"))
        anyDyn = true;
    }
    if (!anyDyn) {
      OnFrame<std::vector<u32>> pids(&rt);
      for (const auto& p : e->props()) {
        compileExpr(p.val);
        pids.push_back(rt.internProp(p.key));
      }
      fc->proto->objLits.push_back(std::move(pids));
      emit(BcOp::NewObj, (u32)fc->proto->objLits.size() - 1);
    } else {
      if (e->props()[0].isSpread) {
        emitVal(JS_UNDEF);  // the first spread makes the object
      } else {
        fc->proto->objLits.push_back({});
        emit(BcOp::NewObj, (u32)fc->proto->objLits.size() - 1);
      }
      for (const auto& p : e->props()) {
        if (p.isSpread) {
          compileExpr(p.val);
          emit(BcOp::CopyProps);
        } else if (p.accKind != 0) {
          emit(BcOp::Dup);
          if (p.keyExpr) {
            compileExpr(p.keyExpr);
            compileExpr(p.val);
            if (needsHome(p.val))
              emit(BcOp::SetHomeObj, 3);
            emit(BcOp::DefAccessorDyn, (p.accKind == 2 ? 1u : 0u) | DEF_NAMES);
          } else {
            compileExpr(p.val);
            if (needsHome(p.val))
              emit(BcOp::SetHomeObj, 2);
            emit(BcOp::DefAccessor, rt.internProp(p.key), p.accKind == 2 ? 1u : 0u);
          }
          emit(BcOp::Pop);
        } else if (p.keyExpr) {
          const size_t outerScopes = fc->scopes.size();
          emit(BcOp::Dup);
          if (isAnon(p.val, AstKind::Class) && evaluatedOften(p.val)) {
            const OnFrame<std::string> key(&rt, "__ck$" + std::to_string(++computedKeySeq));
            emitPropKey(p.keyExpr);
            emit(BcOp::Dup);
            emitBindClassCell(p.val, key);
            classKeys[p.val].var = key;
          } else if (isAnon(p.val, AstKind::Class)) {
            emitPropKey(p.keyExpr);
            emit(BcOp::StoreLocal, classKeys[p.val].local = allocLocal());
          } else {
            compileExpr(p.keyExpr);
            // The key is made before the value is evaluated, which can be seen if either runs code
            const auto plain = [](const Ast* v) { return v->kind == AstKind::Num || v->kind == AstKind::Str || v->kind == AstKind::Func; };
            if (!plain(p.keyExpr) && !plain(p.val))
              emit(BcOp::ToStr, 1);
          }
          compileExpr(p.val);
          fc->scopes.resize(outerScopes);
          if (p.isMethod && needsHome(p.val))
            emit(BcOp::SetHomeObj, 3);
          emit(BcOp::DefAccessorDyn, 3u | (p.isMethod ? DEF_NAMES : namesFunc(p.val)));
          emit(BcOp::Pop);
        } else {
          emit(BcOp::Dup);
          compileExpr(p.val);
          if (p.isMethod && needsHome(p.val))
            emit(BcOp::SetHomeObj, 2);
          if (!p.isMethod && !p.isShorthand && p.key == "__proto__")
            emit(BcOp::DefAccessor, rt.internProp(p.key), LIT_PROTO);
          else
            emit(BcOp::SetProp, addPropIC(rt.internProp(p.key), FIELD_DEFINE));
          emit(BcOp::Pop);
        }
      }
    }
    return;
  }
  case AstKind::Func:
    compileFuncExpr(e, false, {}, {}, false, !e->flag2);
    return;
  case AstKind::Class:
    compileClass(e, true);
    return;
  case AstKind::Seq:
    for (size_t i = 0; i < e->list.size(); i++) {
      compileExpr(e->list[i]);
      if (i + 1 < e->list.size())
        emit(BcOp::Pop);
    }
    return;
  case AstKind::Unary:
    if (e->op == T_DELETE) {
      u32 st = fc->proto->isStrict ? 1u : 0u;
      if ((e->a->kind == AstKind::Member || e->a->kind == AstKind::Index) && e->a->a->kind == AstKind::Super) {
        emitLoadThis();
        emit(BcOp::Pop);
        if (e->a->kind == AstKind::Index) {
          compileExpr(e->a->b);
          emit(BcOp::Pop);
        }
        emitNative([](JSRuntime* r, JSVal, const JSVal*, u32) -> JSVal { r->throwRefError("Unsupported reference to 'super'"); });
        emit(BcOp::CallVal, addCallIC(), 0);
      } else if (e->a->kind == AstKind::Member) {
        if (e->a->flag2)
          rt.throwSyntaxError("Private fields can not be deleted");
        const std::vector<u32> shortJmps = compileDelBase(e->a);
        emit(BcOp::DelProp, rt.internProp(e->a->str), st);
        endDelete(shortJmps);
      } else if (e->a->kind == AstKind::Index) {
        const std::vector<u32> shortJmps = compileDelBase(e->a);
        compileExpr(e->a->b);
        emit(BcOp::DelElem, st);
        endDelete(shortJmps);
      } else if (e->a->kind == AstKind::Ident) {
        if (fc->proto->isStrict)
          rt.throwSyntaxError("Delete of an unqualified identifier in strict mode");
        const VarRef r = resolveRef(e->a->str);
        auto delPlain = [&](const VarRef& v) {
          if (v.kind == VarKind::Global)
            emit(BcOp::DelGlobal, v.idx);
          else
            emitVal(JS_FALSE);
        };
        if (r.kind == VarKind::With)
          emitWithLookup(
              r,
              [&](const VarRef& obj) {
                emitLoadVar(obj);
                emit(BcOp::DelProp, r.idx, 0u);
              },
              [&] { delPlain(r.with->inner); });
        else
          delPlain(r);
      } else {
        compileExpr(e->a);
        emit(BcOp::Pop);
        emitVal(JS_TRUE);
      }
      return;
    }
    if (e->op == T_TYPEOF) {
      compileTypeofArg(e->a);
      emit(BcOp::UnOp, U_TYPEOF);
      return;
    }
    if (e->op == '-' && e->a->kind == AstKind::Num) {
      emitNum(-e->a->num);
      return;
    }
    if (e->op == '+' && e->a->kind == AstKind::Num) {
      emitNum(e->a->num);
      return;
    }
    compileExpr(e->a);
    emit(BcOp::UnOp, e->op == '-' ? U_NEG : e->op == '+'    ? U_POS
                                        : e->op == '~'      ? U_BNOT
                                        : e->op == '!'      ? U_NOT
                                                            : U_VOID);
    return;
  case AstKind::Update: {
    u32 sub = e->op == T_INC ? B_ADD : B_SUB;
    bool pre = e->flag;
    if (e->a->kind == AstKind::Ident) {
      if (fc->proto->isStrict && isStrictBadIdent(e->a->str))
        rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
      const VarRef r = resolveRef(e->a->str);
      const u32 base = emitWithBase(r);
      emitLoadRef(r, base);
      emit(BcOp::UnOp, U_TONUMERIC);
      if (!pre)
        emit(BcOp::Dup);
      emitNum(1.0);
      emit(BcOp::BinOp, sub, 1);
      emitAssignRef(r, base);
      if (!pre)
        emit(BcOp::Pop);
    } else if (e->a->kind == AstKind::Member) {
      const MemberRef ref = memberRef(e->a);
      compileExpr(e->a->a);
      if (pre) {
        emit(BcOp::Dup);
        emitGetMember(ref);
        emit(BcOp::UnOp, U_TONUMERIC);
        emitNum(1.0);
        emit(BcOp::BinOp, sub, 1);
        emitSetMember(ref);
      } else {
        u32 to = allocLocal(), told = allocLocal();
        emit(BcOp::StoreLocal, to);
        emitGetMember(ref);
        emit(BcOp::UnOp, U_TONUMERIC);
        emit(BcOp::StoreLocal, told);
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, to);
        emit(BcOp::LoadLocal, told);
        emitNum(1.0);
        emit(BcOp::BinOp, sub, 1);
        emitSetMember(ref);
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, told);
      }
    } else if (e->a->kind == AstKind::Index) {
      u32 ic = addElemIC();
      u32 to = allocLocal(), ti = allocLocal(), told = allocLocal();
      compileExpr(e->a->a);
      emit(BcOp::StoreLocal, to);
      emit(BcOp::Pop);
      compileExpr(e->a->b);
      emit(BcOp::StoreLocal, ti);
      emit(BcOp::Pop);
      emit(BcOp::LoadLocal, to);
      emit(BcOp::LoadLocal, ti);
      emit(BcOp::GetElem, ic);
      emit(BcOp::UnOp, U_TONUMERIC);
      emit(BcOp::StoreLocal, told);
      emit(BcOp::Pop);
      emit(BcOp::LoadLocal, to);
      emit(BcOp::LoadLocal, ti);
      emit(BcOp::LoadLocal, told);
      emitNum(1.0);
      emit(BcOp::BinOp, sub, 1);
      emit(BcOp::SetElem, ic);
      if (!pre) {
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, told);
      }
    } else {
      compileExpr(e->a);
      emit(BcOp::Pop);
      emit(BcOp::ThrowConst, 1);
      emitVal(JS_UNDEF);
    }
    return;
  }
  case AstKind::Logical: {
    OnFrame<std::vector<const Ast*>> chain(&rt);
    const Ast* cur = e;
    while (cur->kind == AstKind::Logical) {
      chain.push_back(cur);
      cur = cur->a;
    }
    compileExpr(cur);
    for (int i = (int)chain.size() - 1; i >= 0; i--) {
      const Ast* node = chain[(size_t)i];
      emit(BcOp::Dup);
      u32 j = emit(node->op == T_OROR ? BcOp::JmpTrue : node->op == T_ANDAND ? BcOp::JmpFalse
                                                                             : BcOp::JmpNotNullish);
      emit(BcOp::Pop);
      compileExpr(node->b);
      patch(j, curPc());
    }
    return;
  }
  case AstKind::Binary: {
    if (e->op == T_IN && e->a->kind == AstKind::PrivIdent) {
      const PrivName& n = resolvePriv(e->a->str);
      const u32 pid = n.kind == PrivName::Field ? n.pid : n.brand;
      compileExpr(e->b);
      emit(BcOp::HasPriv, pid);
      return;
    }
    OnFrame<std::vector<const Ast*>> chain(&rt);
    const Ast* cur = e;
    while (cur->kind == AstKind::Binary && !(cur->op == T_IN && cur->a->kind == AstKind::PrivIdent)) {
      chain.push_back(cur);
      cur = cur->a;
    }
    compileExpr(cur);
    for (int i = (int)chain.size() - 1; i >= 0; i--) {
      compileExpr(chain[(size_t)i]->b);
      emit(BcOp::BinOp, tokToBinSub(chain[(size_t)i]->op));
    }
    return;
  }
  case AstKind::Ternary: {
    OnFrame<std::vector<u32>> endJmps(&rt);
    const Ast* cur = e;
    while (cur->kind == AstKind::Ternary) {
      compileExpr(cur->a);
      u32 jf = emit(BcOp::JmpFalse);
      compileExpr(cur->b);
      endJmps.push_back(emit(BcOp::Jmp));
      patch(jf, curPc());
      cur = cur->c;
    }
    compileExpr(cur);
    u32 endPc = curPc();
    for (u32 je : endJmps)
      patch(je, endPc);
    return;
  }
  case AstKind::Assign: {
    if (e->op == T_ANDANDEQ || e->op == T_OROREQ || e->op == T_NULLISHEQ) {
      BcOp jmpOp = (e->op == T_OROREQ) ? BcOp::JmpTrue : (e->op == T_ANDANDEQ) ? BcOp::JmpFalse
                                                                               : BcOp::JmpNotNullish;
      if (e->a->kind == AstKind::Ident) {
        const VarRef r = resolveRef(e->a->str);
        const u32 base = emitWithBase(r);
        emitLoadRef(r, base);
        emit(BcOp::Dup);
        u32 jSkip = emit(jmpOp);
        emit(BcOp::Pop);
        compileExpr(e->b);
        emitAssignRef(r, base);
        patch(jSkip, curPc());
      } else if (e->a->kind == AstKind::Member) {
        const MemberRef ref = memberRef(e->a);
        u32 to = allocLocal();
        compileExpr(e->a->a);
        emit(BcOp::StoreLocal, to);
        emitGetMember(ref);
        emit(BcOp::Dup);
        u32 jSkip = emit(jmpOp);
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, to);
        compileExpr(e->b);
        emitSetMember(ref);
        patch(jSkip, curPc());
      } else if (e->a->kind == AstKind::Index) {
        u32 ic = addElemIC();
        u32 to = allocLocal(), ti = allocLocal();
        compileExpr(e->a->a);
        emit(BcOp::StoreLocal, to);
        emit(BcOp::Pop);
        compileExpr(e->a->b);
        emit(BcOp::StoreLocal, ti);
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, to);
        emit(BcOp::LoadLocal, ti);
        emit(BcOp::GetElem, ic);
        emit(BcOp::Dup);
        u32 jSkip = emit(jmpOp);
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, to);
        emit(BcOp::LoadLocal, ti);
        compileExpr(e->b);
        emit(BcOp::SetElem, ic);
        patch(jSkip, curPc());
      } else {
        rt.throwSyntaxError("Invalid left-hand side in assignment");
      }
      return;
    }
    bool comp = (e->op != '=');
    u32 sub = tokToBinSub(e->op);
    if (!comp && (e->a->kind == AstKind::ArrLit || e->a->kind == AstKind::ObjLit ||
                  e->a->kind == AstKind::ArrPat || e->a->kind == AstKind::ObjPat)) {
      compileExpr(e->b);
      emit(BcOp::Dup);
      compilePatBind(e->a, false, 0);
      return;
    }
    if (e->a->kind == AstKind::Ident) {
      if (fc->proto->isStrict && isStrictBadIdent(e->a->str))
        rt.throwSyntaxError("Unexpected eval or arguments in strict mode");
      const VarRef r = resolveRef(e->a->str);
      const u32 base = emitWithBase(r);
      if (comp)
        emitLoadRef(r, base);
      compileExpr(e->b);
      if (comp)
        emit(BcOp::BinOp, sub);
      emitAssignRef(r, base);
    } else if (e->a->kind == AstKind::Member) {
      const MemberRef ref = memberRef(e->a);
      compileExpr(e->a->a);
      if (comp) {
        emit(BcOp::Dup);
        emitGetMember(ref);
      }
      compileExpr(e->b);
      if (comp)
        emit(BcOp::BinOp, sub);
      emitSetMember(ref);
    } else if (e->a->kind == AstKind::Index) {
      u32 ic = addElemIC();
      if (!comp) {
        compileExpr(e->a->a);
        compileExpr(e->a->b);
        compileExpr(e->b);
        emit(BcOp::SetElem, ic);
      } else {
        u32 to = allocLocal(), ti = allocLocal();
        compileExpr(e->a->a);
        emit(BcOp::StoreLocal, to);
        emit(BcOp::Pop);
        compileExpr(e->a->b);
        emit(BcOp::StoreLocal, ti);
        emit(BcOp::Pop);
        emit(BcOp::LoadLocal, to);
        emit(BcOp::LoadLocal, ti);
        emit(BcOp::LoadLocal, to);
        emit(BcOp::LoadLocal, ti);
        emit(BcOp::GetElem, ic);
        compileExpr(e->b);
        emit(BcOp::BinOp, sub);
        emit(BcOp::SetElem, ic);
      }
    } else {
      if (e->a->kind != AstKind::Call)
        rt.throwSyntaxError("Invalid left-hand side in assignment");
      compileExpr(e->a);
      emit(BcOp::Pop);
      compileExpr(e->b);
      emit(BcOp::Pop);
      emit(BcOp::ThrowConst, 1);
      emitVal(JS_UNDEF);
    }
    return;
  }
  case AstKind::Member:
    if (hasOptInChain(e)) {
      OnFrame<std::vector<u32>> sj(&rt);
      compileOptNode(e, sj);
      u32 jEnd = emit(BcOp::Jmp);
      for (u32 j : sj)
        patch(j, curPc());
      emitVal(JS_UNDEF);
      patch(jEnd, curPc());
      return;
    }
    if (e->a->kind == AstKind::Super) {
      emitSuperProp(rt.internProp(e->str));
      return;
    }
    compileExpr(e->a);
    emitGetMember(memberRef(e));
    return;
  case AstKind::Index:
    if (hasOptInChain(e)) {
      OnFrame<std::vector<u32>> sj(&rt);
      compileOptNode(e, sj);
      u32 jEnd = emit(BcOp::Jmp);
      for (u32 j : sj)
        patch(j, curPc());
      emitVal(JS_UNDEF);
      patch(jEnd, curPc());
      return;
    }
    if (e->a->kind == AstKind::Super) {
      emitSuperElem(e->b);
      return;
    }
    compileExpr(e->a);
    compileExpr(e->b);
    emit(BcOp::GetElem, addElemIC());
    return;
  case AstKind::New: {
    if (!hasSpread(e->list) && e->list.size() == 1 && e->a->kind == AstKind::Ident &&
        !findLiveImport(e->a->str) && resolveRef(e->a->str).kind == VarKind::Global) {
      int tk = -1;
      if (e->a->str == "Float64Array")
        tk = TA_F64;
      else if (e->a->str == "Int32Array")
        tk = TA_I32;
      else if (e->a->str == "Uint8Array")
        tk = TA_U8;
      else if (e->a->str == "Float32Array")
        tk = TA_F32;
      else if (e->a->str == "Uint32Array")
        tk = TA_U32;
      else if (e->a->str == "Int16Array")
        tk = TA_I16;
      else if (e->a->str == "Uint16Array")
        tk = TA_U16;
      else if (e->a->str == "Float16Array")
        tk = TA_F16;
      else if (e->a->str == "Int8Array")
        tk = TA_I8;
      else if (e->a->str == "BigInt64Array")
        tk = TA_I64;
      else if (e->a->str == "BigUint64Array")
        tk = TA_U64;
      if (tk >= 0) {
        compileExpr(e->list[0]);
        emit(BcOp::NewTyped, (u32)tk);
        return;
      }
    }
    compileExpr(e->a);
    if (hasSpread(e->list)) {
      emitVal(JS_UNDEF);
      compileSpreadArray(e->list, true);
      emit(BcOp::CallSpread, 2, addCallIC(e));
    } else {
      for (const Ast* a : e->list)
        compileExpr(a);
      emit(BcOp::Construct, addCallIC(e), (u32)e->list.size());
    }
    return;
  }
  case AstKind::Call: {
    if (hasOptInChain(e)) {
      OnFrame<std::vector<u32>> sj(&rt);
      compileOptNode(e, sj);
      u32 jEnd = emit(BcOp::Jmp);
      for (u32 j : sj)
        patch(j, curPc());
      emitVal(JS_UNDEF);
      patch(jEnd, curPc());
      return;
    }
    bool sp = hasSpread(e->list);
    // super(...) constructor call
    if (e->a->kind == AstKind::Super) {
      if (sp || fc->isArrow || (fc->isEval && checksSuper())) {
        emitLoadNewThis();
        compileSpreadArray(e->list, true);
        if (fc->isGlobal)
          emitVal(JS_UNDEF);
        else
          emitLoadVar(resolveVar("<new.target>"));
        emit(BcOp::CallSpread, 3);  // super spread
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        if (fc->isGlobal)
          emitVal(JS_UNDEF);
        else
          emitLoadVar(resolveVar("<new.target>"));
        emit(BcOp::CallSuper, (u32)e->list.size());
      }
      emitBindThis();
      FnCtx* dctx = fc;
      while (dctx && dctx->isArrow)
        dctx = dctx->parent;
      if (dctx && !dctx->derivedFieldsInitVar.empty())
        emitCallFieldsInit(dctx->derivedFieldsInitVar);
      return;
    }
    // Fast Math intrinsics when Math is unshadowed
    if (!sp && e->a->kind == AstKind::Member && e->a->a->kind == AstKind::Ident &&
        e->a->a->str == "Math" && !findLiveImport("Math") && resolveRef("Math").kind == VarKind::Global) {
      const std::string& m = e->a->str;
      int msub = -1;
      if (e->list.size() == 1) {
        if (m == "sqrt")
          msub = M_SQRT;
        else if (m == "abs")
          msub = M_ABS;
        else if (m == "floor")
          msub = M_FLOOR;
        else if (m == "ceil")
          msub = M_CEIL;
        else if (m == "fround")
          msub = M_FROUND;
        else if (m == "clz32")
          msub = M_CLZ32;
      } else if (e->list.size() == 2) {
        if (m == "min")
          msub = M_MIN;
        else if (m == "max")
          msub = M_MAX;
        else if (m == "imul")
          msub = M_IMUL;
      }
      if (msub >= 0) {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::Math, (u32)msub);
        return;
      }
    }
    // Method calls: obj.m(args) / super.m(args) / obj[k](args)
    if (e->a->kind == AstKind::Member) {
      if (e->a->a->kind == AstKind::Super) {
        emitSuperMethod(e->a);
      } else {
        compileExpr(e->a->a);
        emit(BcOp::Dup);
        emitGetMember(memberRef(e->a));
      }
      if (sp) {
        emit(BcOp::Swap);
        compileSpreadArray(e->list, true);
        emit(BcOp::CallSpread, 1, addCallIC(e));
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::CallMethod, addCallIC(e), (u32)e->list.size());
      }
      return;
    }
    if (e->a->kind == AstKind::Index) {
      if (e->a->a->kind == AstKind::Super) {
        emitSuperMethod(e->a);
      } else {
        compileExpr(e->a->a);
        emit(BcOp::Dup);
        compileExpr(e->a->b);
        emit(BcOp::GetElem, addElemIC());
      }
      if (sp) {
        emit(BcOp::Swap);
        compileSpreadArray(e->list, true);
        emit(BcOp::CallSpread, 1, addCallIC(e));
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::CallMethod, addCallIC(e), (u32)e->list.size());
      }
      return;
    }
    // Direct eval(...) call (ES §13.3.6.1): capture enclosing lexical/local scope & strictness!
    if (e->a->kind == AstKind::Ident && e->a->str == "eval") {
      EvalSite site;
      site.isStrict = fc->proto->isStrict;
      site.isGlobal = fc->isGlobal || (fc->isEval && fc->evalParentGlobal && !fc->proto->isStrict);
      site.allowed = (u8)e->op;
      for (const auto& cs : classScopes)
        for (const auto& kv : cs.privPids)
          site.privPids[kv.first] = kv.second;
      OnFrame<std::unordered_set<std::string>> seenNames(&rt);
      if (!atGlobalScope()) {
        for (int si = (int)fc->scopes.size() - 1; si >= 0; si--) {
          for (const auto& kv : fc->scopes[(size_t)si])
            if (isEvalName(kv.first) && seenNames.insert(kv.first).second &&
                kv.second < fc->localCaptured.size() && fc->localCaptured[kv.second]) {
              bool isLex = fc->inParams || (kv.second < fc->localIsLexical.size() && fc->localIsLexical[kv.second]);
              site.bindings.push_back(EvalBinding{kv.first, true, isLex, kv.second, 0, fc->localIsConst[kv.second]});
            }
        }
        for (FnCtx* p = fc->parent; p; p = p->parent) {
          for (int si = (int)p->scopes.size() - 1; si >= 0; si--) {
            for (const auto& kv : p->scopes[(size_t)si]) {
              if (isEvalName(kv.first) && seenNames.insert(kv.first).second) {
                int uv = resolveUpvalIn(fc, kv.first);
                if (uv >= 0)
                  site.bindings.push_back(EvalBinding{kv.first, false, false, (u32)uv, 0, constUpval((u32)uv)});
              }
            }
          }
          for (const auto& kv : p->upvalMap) {
            if (isEvalName(kv.first) && seenNames.insert(kv.first).second) {
              int uv = resolveUpvalIn(fc, kv.first);
              if (uv >= 0)
                site.bindings.push_back(EvalBinding{kv.first, false, false, (u32)uv, 0, constUpval((u32)uv)});
            }
          }
        }
        for (const auto& kv : fc->upvalMap)
          if (isEvalName(kv.first) && seenNames.insert(kv.first).second)
            site.bindings.push_back(EvalBinding{kv.first, false, false, kv.second, 0, constUpval(kv.second)});
      }
      if (hasAnyWith()) {
        const WithRef all = collectWithChain("");
        for (size_t i = 0; i < all.objs.size(); i++) {
          site.bindings.erase(std::remove_if(site.bindings.begin(), site.bindings.end(), [&](const EvalBinding& b) { return b.name == all.names[i]; }),
                              site.bindings.end());
          site.bindings.push_back(EvalBinding{all.names[i], all.objs[i].kind == VarKind::Cell, false, all.objs[i].idx});
        }
        site.withs = all.names;
        for (EvalBinding& b : site.bindings)
          if (b.name[0] != '\x01')
            b.withs = (u32)collectWithChain(b.name).objs.size();
      }
      u32 siteIdx = (u32)fc->proto->evalSites.size();
      site.once = fc->ownEvalVars && fc->loops.empty() && !siteIdx;
      fc->proto->evalSites.push_back(std::move(site));
      emitLoadVar(resolveRef("eval"));
      if (e->list.empty()) {
        emitVal(JS_UNDEF);
      } else if (sp) {
        compileSpreadArray(e->list, true);
        emitNum(0.0);
        emit(BcOp::GetElem, addElemIC());
      } else {
        compileExpr(e->list[0]);
        for (size_t i = 1; i < e->list.size(); i++) {
          compileExpr(e->list[i]);
          emit(BcOp::Pop);
        }
      }
      emit(BcOp::DirectEval, siteIdx);
      return;
    }
    // Inside with(obj), calling an identifier `f(args)` passes `obj` as `this` if `f` is on `obj`
    if (e->a->kind == AstKind::Ident && nameGivesThis(e->a->str)) {
      emitLoadCallee(resolveRef(e->a->str));
      if (sp) {
        emit(BcOp::Swap);
        compileSpreadArray(e->list, true);
        emit(BcOp::CallSpread, 1, addCallIC(e));
      } else {
        for (const Ast* a : e->list)
          compileExpr(a);
        emit(BcOp::CallMethod, addCallIC(e), (u32)e->list.size());
      }
      return;
    }
    // Regular call
    if ((fc->isGlobal || fc->proto->isIife) && fc->loops.empty() && e->a->kind == AstKind::Func && e->a->str.empty())
      compileFuncExpr(e->a, false, {}, {}, false, false, true);
    else
      compileExpr(e->a);
    if (sp) {
      emitVal(JS_UNDEF);
      compileSpreadArray(e->list, true);
      emit(BcOp::CallSpread, 0, addCallIC(e));
    } else {
      for (const Ast* a : e->list)
        compileExpr(a);
      emit(BcOp::CallVal, addCallIC(e), (u32)e->list.size());
    }
    return;
  }
  default:
    emitVal(JS_UNDEF);
    return;
  }
}
