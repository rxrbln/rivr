// Disk image of a Linux/i860 test batch (tests/i860/batch.sh): packs the
// programs behind the boot disk, unpacks the results the guest init wrote
// (DIR/NAME.out, .err, .code; the code and run time of each on stdout).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
//
// Layout, all numbers little-endian:
//   0        bootdisk.img (boot block, kernel), at most 8 MiB
//   8 MiB    header: "RIVRI860", u32 version 1, u32 count, u32 time limit
//            in ms, u32 nonce, u64 result offset, u64 result size, u64
//            offset of the first entry; entries: u32 name length, u32 size,
//            name, program
//   result   at a 1 MiB boundary, zeroed. Per program: u32 "RES1", index,
//            wait status, flags (1 timeout, 2 truncated), µs, stdout length,
//            stderr length, 0, then stdout, stderr. At the end: u32 "END1",
//            count, nonce, 0
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <fcntl.h>
#include <string>
#include <string_view>
#include <sys/stat.h>
#include <unistd.h>
#include <vector>

namespace {

constexpr uint64_t MiB = 1 << 20, IN_OFF = 8 * MiB, HDR = 64;
constexpr uint32_t REC_MAGIC = 0x31534552, END_MAGIC = 0x31444e45, REC = 32;
constexpr std::string_view MAGIC = "RIVRI860";

int fail(const char* fmt, const char* a = "", const char* b = "") {
  fprintf(stderr, "disktool: ");
  fprintf(stderr, fmt, a, b);
  fputc('\n', stderr);
  return 2;
}

void put32(uint8_t* p, uint32_t v) {
  for (int i = 0; i < 4; i++)
    p[i] = v >> 8 * i;
}

void put64(uint8_t* p, uint64_t v) {
  put32(p, v);
  put32(p + 4, v >> 32);
}

uint32_t get32(const uint8_t* p) {
  return p[0] | p[1] << 8 | p[2] << 16 | uint32_t(p[3]) << 24;
}

uint64_t get64(const uint8_t* p) {
  return get32(p) | uint64_t(get32(p + 4)) << 32;
}

bool read_file(const std::string& path, std::vector<uint8_t>& data) {
  int fd = open(path.c_str(), O_RDONLY);
  struct stat st;
  if (fd < 0 || fstat(fd, &st)) {
    if (fd >= 0)
      close(fd);
    return false;
  }
  data.resize(st.st_size);
  size_t done = 0;
  while (done < data.size()) {
    ssize_t n = read(fd, data.data() + done, data.size() - done);
    if (n <= 0)
      break;
    done += n;
  }
  close(fd);
  return done == data.size();
}

bool read_at(int fd, void* p, size_t n, uint64_t pos) {
  for (char* c = static_cast<char*>(p); n;) {
    ssize_t r = pread(fd, c, n, pos);
    if (r <= 0)
      return false;
    c += r;
    pos += r;
    n -= r;
  }
  return true;
}

bool write_all(int fd, const void* p, size_t n, uint64_t pos) {
  for (const char* c = static_cast<const char*>(p); n;) {
    ssize_t r = pwrite(fd, c, n, pos);
    if (r <= 0)
      return false;
    c += r;
    pos += r;
    n -= r;
  }
  return true;
}

bool write_file(const std::string& path, const void* p, size_t n) {
  int fd = open(path.c_str(), O_WRONLY | O_CREAT | O_TRUNC, 0644);
  if (fd < 0)
    return false;
  bool ok = write_all(fd, p, n, 0);
  return close(fd) == 0 && ok;
}

bool valid_name(std::string_view n) {
  return !n.empty() && n.size() < 256 && n != "." && n != ".." &&
         n.find('/') == std::string_view::npos && n.find('\0') == std::string_view::npos;
}

// pack IMG BOOTDISK LIMIT_MS NONCE RESULT_MB DIR NAME...
int pack(int argc, char** argv) {
  std::string img = argv[0], dir = argv[5];
  uint32_t limit = strtoul(argv[2], nullptr, 0), nonce = strtoul(argv[3], nullptr, 0);
  uint64_t result_size = strtoull(argv[4], nullptr, 0) * MiB;
  std::vector<uint8_t> data;
  if (!read_file(argv[1], data))
    return fail("cannot read %s", argv[1]);
  if (data.size() > IN_OFF)
    return fail("%s exceeds 8 MiB", argv[1]);
  int fd = open(img.c_str(), O_RDWR | O_CREAT | O_TRUNC, 0644);
  if (fd < 0)
    return fail("cannot create %s: %s", img.c_str(), strerror(errno));
  bool ok = write_all(fd, data.data(), data.size(), 0);
  uint64_t pos = IN_OFF + HDR;
  int count = argc - 6;
  for (int i = 6; i < argc && ok; i++) {
    std::string_view name = argv[i];
    if (!valid_name(name))
      return fail("invalid program name '%s'", argv[i]);
    std::string path = dir + "/" + argv[i];
    if (!read_file(path, data))
      return fail("cannot read %s", path.c_str());
    if (data.size() > UINT32_MAX)
      return fail("%s is too large", path.c_str());
    uint8_t h[8];
    put32(h, name.size());
    put32(h + 4, data.size());
    ok = write_all(fd, h, 8, pos) && write_all(fd, name.data(), name.size(), pos + 8) &&
         write_all(fd, data.data(), data.size(), pos + 8 + name.size());
    pos += 8 + name.size() + data.size();
  }
  uint64_t result = (pos + MiB - 1) / MiB * MiB;
  // the guest's off_t is 64-bit, its file sizes and lengths are 32-bit
  if (result + result_size > INT32_MAX)
    return fail("image exceeds 2 GiB");
  uint8_t h[HDR] = {};
  memcpy(h, MAGIC.data(), MAGIC.size());
  put32(h + 8, 1);
  put32(h + 12, count);
  put32(h + 16, limit);
  put32(h + 20, nonce);
  put64(h + 24, result);
  put64(h + 32, result_size);
  put64(h + 40, IN_OFF + HDR);
  ok = ok && write_all(fd, h, HDR, IN_OFF) && ftruncate(fd, result + result_size) == 0;
  if (close(fd) || !ok)
    return fail("cannot write %s: %s", img.c_str(), strerror(errno));
  return 0;
}

// unpack IMG DIR NAME...: 0 when the batch completed, 1 otherwise
int unpack(int argc, char** argv) {
  std::string img = argv[0], dir = argv[1];
  int fd = open(img.c_str(), O_RDONLY);
  struct stat st;
  uint8_t h[HDR], r[REC];
  if (fd < 0 || fstat(fd, &st) || !read_at(fd, h, HDR, IN_OFF))
    return fail("cannot read %s", img.c_str());
  uint32_t count = get32(h + 12), nonce = get32(h + 20);
  uint64_t pos = get64(h + 24), end = pos + get64(h + 32);
  if (std::string_view(reinterpret_cast<const char*>(h), 8) != MAGIC ||
      count != uint32_t(argc - 2) || end > uint64_t(st.st_size))
    return fail("%s does not hold this batch", img.c_str());
  std::string summary;
  std::vector<uint8_t> data;
  uint32_t i = 0, timeouts = 0, truncated = 0;
  for (; pos + REC <= end && read_at(fd, r, REC, pos) && get32(r) == REC_MAGIC; i++) {
    uint32_t status = get32(r + 8), flags = get32(r + 12), us = get32(r + 16);
    uint64_t out = get32(r + 20), err = get32(r + 24);
    if (get32(r + 4) != i || i >= count || pos + REC + out + err > end)
      return fail("corrupt result record in %s", img.c_str());
    data.resize(out + err);
    if (!read_at(fd, data.data(), data.size(), pos + REC))
      return fail("cannot read %s", img.c_str());
    const char* name = argv[2 + i];
    // like a shell: exit code, or 128 + the signal number
    int code = (status & 0x7f) ? 128 + (status & 0x7f) : (status >> 8) & 0xff;
    std::string base = dir + "/" + name;
    std::string c = std::to_string(code) + "\n";
    if (!write_file(base + ".out", data.data(), out) ||
        !write_file(base + ".err", data.data() + out, err) ||
        !write_file(base + ".code", c.data(), c.size()))
      return fail("cannot write the results of %s", base.c_str());
    summary += std::string(name) + " " + std::to_string(code) + " " + std::to_string(us) + " us";
    if (flags & 1) {
      summary += " timeout";
      timeouts++;
    }
    if (flags & 2) {
      summary += " truncated";
      truncated++;
    }
    summary += "\n";
    pos += REC + out + err;
  }
  fwrite(summary.data(), 1, summary.size(), stdout);
  if (timeouts)
    fprintf(stderr, "disktool: %u of %u programs exceeded the time limit\n", timeouts, count);
  if (truncated)
    fprintf(stderr, "disktool: the output of %u programs was truncated, the result area is full\n", truncated);
  bool done = i == count && pos + 16 <= end && read_at(fd, r, 16, pos) &&
              get32(r) == END_MAGIC && get32(r + 4) == count && get32(r + 8) == nonce;
  close(fd);
  if (!done) {
    fprintf(stderr, "disktool: incomplete batch: results of %u of %u programs\n", i, count);
    return 1;
  }
  return truncated ? 1 : 0;
}

}  // namespace

int main(int argc, char** argv) {
  std::string_view cmd = argc > 1 ? argv[1] : "";
  if (cmd == "pack" && argc >= 8)
    return pack(argc - 2, argv + 2);
  if (cmd == "unpack" && argc >= 4)
    return unpack(argc - 2, argv + 2);
  fprintf(stderr, "usage: disktool pack IMG BOOTDISK LIMIT_MS NONCE RESULT_MB DIR NAME...\n"
                  "       disktool unpack IMG DIR NAME...\n");
  return 2;
}
