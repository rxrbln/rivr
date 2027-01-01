// Packed texts of Unicode CLDR: each language is unpacked when it is first asked for
// Copyright (C) 2027 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only

#ifndef LIB_INTL_BLOCK_H
#define LIB_INTL_BLOCK_H

#include "../deflate/inflate.h"

#include <atomic>
#include <cstddef>
#include <cstdint>
#include <cstring>
#include <memory>
#include <new>
#include <string_view>

namespace intl::data {

// Where the block of a language begins, its size when unpacked, and how many texts it has
struct Block {
    uint32_t at, size, count;
};

// Bytes in words whose low byte is the first one, on all machines
struct Bytes {
    const uint64_t* words;

    constexpr uint8_t operator[](size_t i) const { return static_cast<uint8_t>(words[i / 8] >> (i % 8 * 8)); }
};

// The texts of one language. Without memory, or if the block is damaged, it is empty: the locale then has what its parents have
class Sheet {
public:
    Sheet() = default;
    Sheet(const uint64_t* words, const Block& block, size_t end) {
        if (block.count == 0) return;
        std::unique_ptr<char[]> text(new (std::nothrow) char[block.size]);
        std::unique_ptr<Entry[]> entries(new (std::nothrow) Entry[block.count]);
        if (!text || !entries) return;
        flate::BitReader<Bytes> bits{{words}, end, block.at, 0u, 0u};
        flate::Buffer out{reinterpret_cast<uint8_t*>(text.get()), block.size};
        if (!flate::inflate(bits, out) || out.size != block.size || !read(text.get(), block, entries.get())) return;
        _text = std::move(text);
        _entries = std::move(entries);
        _count = block.count;
    }

    std::string_view find(uint16_t locale, uint16_t key) const { // without data() if there is none
        const uint32_t wanted = place(locale, key);
        size_t lo = 0, hi = _count;
        while (lo < hi) {
            const size_t mid = (lo + hi) / 2;
            if (_entries[mid].place < wanted) lo = mid + 1;
            else hi = mid;
        }
        if (lo == _count || _entries[lo].place != wanted) return {};
        return {_text.get() + _entries[lo].at, _entries[lo].size};
    }
    size_t           count() const { return _count; }
    std::string_view text(size_t i) const { return {_text.get() + _entries[i].at, _entries[i].size}; } // in the order of their places

private:
    struct Entry {
        uint32_t place, at, size;
    };
    std::unique_ptr<char[]>  _text;
    std::unique_ptr<Entry[]> _entries;
    size_t                   _count = 0;

    static uint32_t place(uint32_t locale, uint32_t key) { return locale << 16 | key; }

    // For each locale its number, the number of its texts, and for each of them the distance from the last key and the text up to \0
    static bool read(const char* text, const Block& block, Entry* to) {
        size_t at = 0, n = 0;
        const auto number = [&](uint32_t& out) {
            out = 0;
            for (unsigned shift = 0; at < block.size && shift < 21; shift += 7) {
                const uint8_t byte = static_cast<uint8_t>(text[at++]);
                out |= static_cast<uint32_t>(byte & 0x7fu) << shift;
                if (byte < 0x80u) return true;
            }
            return false;
        };
        while (at < block.size) {
            uint32_t locale, left, key = ~0u, step;
            if (!number(locale) || !number(left) || locale > 0xffffu || left > block.count - n) return false;
            for (; left > 0; --left) {
                if (!number(step)) return false;
                key += step + 1;
                const void* end = std::memchr(text + at, 0, block.size - at);
                if (!end || key > 0xffffu || (n && to[n - 1].place >= place(locale, key))) return false;
                const size_t size = static_cast<size_t>(static_cast<const char*>(end) - (text + at));
                to[n++] = {place(locale, key), static_cast<uint32_t>(at), static_cast<uint32_t>(size)};
                at += size + 1;
            }
        }
        return n == block.count;
    }
};

// The blocks of one kind of data. What is unpacked stays until the program ends
template <size_t Languages, class Part = Sheet> class Area {
public:
    constexpr Area(const uint64_t* words, const Block (&blocks)[Languages + 1]) : _words(words), _blocks(blocks) {}

    const Part& sheet(size_t language) {
        const Part* known = _sheets[language].load(std::memory_order_acquire);
        return known ? *known : unpack(language);
    }

private:
    const uint64_t*           _words;
    const Block*              _blocks;
    std::atomic<const Part*> _sheets[Languages] = {};

    const Part& unpack(size_t language) {
        static const Part none;
        const Part* made = new (std::nothrow) Part(_words, _blocks[language], _blocks[language + 1].at);
        if (!made) return none;
        const Part* first = nullptr; // another thread can have been faster
        if (_sheets[language].compare_exchange_strong(first, made, std::memory_order_acq_rel)) return *made;
        delete made;
        return *first;
    }
};

} // namespace intl::data

#endif
