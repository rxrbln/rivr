// The text format of WebAssembly: symbolic expressions, and modules made from them
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once

#include <cstdint>
#include <string>
#include <string_view>
#include <vector>

namespace rivr_wasm {

struct SExpr {
  enum Kind : uint8_t { List,
                        Word,
                        String };
  Kind kind = List;
  size_t pos = 0;           // in the text
  std::string text;         // of a word, or the bytes of a string
  std::vector<SExpr> items;  // of a list

  // The word that a list begins with
  std::string_view head() const { return kind == List && !items.empty() && items[0].kind == Word ? std::string_view(items[0].text) : std::string_view(); }
  bool is(std::string_view word) const { return kind == Word && text == word; }
  bool isList(std::string_view word) const { return kind == List && head() == word; }
  bool isId() const { return kind == Word && text[0] == '$'; }
};

// Reads the expressions of a text. Annotations are checked and left out
bool readText(std::string_view text, std::vector<SExpr>& out, std::string& err);

// Makes the binary format of a module from its fields
bool encodeModule(const SExpr* fields, size_t n, std::vector<uint8_t>& out, std::string& err);

// Numbers as the text has them. False if they are malformed or out of range; integers have a sign only if `hasSign`
bool readInt(std::string_view s, unsigned bits, bool hasSign, uint64_t& out);
bool readF32(std::string_view s, uint32_t& bits);
bool readF64(std::string_view s, uint64_t& bits);
// The shape and the lanes after v128.const: the 16 bytes, and how many words these were
bool readV128(const SExpr* p, const SExpr* end, uint8_t (&bytes)[16], size_t& used);

}  // namespace rivr_wasm
