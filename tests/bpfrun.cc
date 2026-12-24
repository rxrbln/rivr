// rivr - standalone RFC 9669 eBPF ELF64 (little- and big-endian) VM runner for tests
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cerrno>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <vector>
#include <fcntl.h>
#include <sys/mman.h>
#include <unistd.h>

using u8 = uint8_t;
using u16 = uint16_t;
using u32 = uint32_t;
using u64 = uint64_t;
using i8 = int8_t;
using i16 = int16_t;
using i32 = int32_t;
using i64 = int64_t;

static u16 rd16(const u8* p, bool be) {
  return be ? (u16)((u16)p[0] << 8 | p[1]) : (u16)((u16)p[1] << 8 | p[0]);
}
static u32 rd32(const u8* p, bool be) {
  return be ? ((u32)p[0] << 24 | (u32)p[1] << 16 | (u32)p[2] << 8 | p[3])
            : ((u32)p[3] << 24 | (u32)p[2] << 16 | (u32)p[1] << 8 | p[0]);
}
static u64 rd64(const u8* p, bool be) {
  return be ? ((u64)rd32(p, true) << 32 | rd32(p + 4, true))
            : ((u64)rd32(p + 4, false) << 32 | rd32(p, false));
}
static void wr16(u8* p, u16 v, bool be) {
  if (be) {
    p[0] = (u8)(v >> 8);
    p[1] = (u8)v;
  } else {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
  }
}
static void wr32(u8* p, u32 v, bool be) {
  if (be) {
    p[0] = (u8)(v >> 24);
    p[1] = (u8)(v >> 16);
    p[2] = (u8)(v >> 8);
    p[3] = (u8)v;
  } else {
    p[0] = (u8)v;
    p[1] = (u8)(v >> 8);
    p[2] = (u8)(v >> 16);
    p[3] = (u8)(v >> 24);
  }
}
static void wr64(u8* p, u64 v, bool be) {
  if (be) {
    wr32(p, (u32)(v >> 32), true);
    wr32(p + 4, (u32)v, true);
  } else {
    wr32(p, (u32)v, false);
    wr32(p + 4, (u32)(v >> 32), false);
  }
}

struct Seg {
  u64 va, end;
  std::vector<u8> data;
};

struct VM {
  bool be = false;
  const char* exePath = nullptr;
  std::vector<Seg> segs;
  static constexpr u64 FRAME_SZ = 131072;
  static constexpr u64 MAX_DEPTH = 4096;
  static constexpr u64 STACK_SIZE = FRAME_SZ * MAX_DEPTH;
  static constexpr u64 HEAP_SIZE = 64 * 1024 * 1024;
  static constexpr u64 STACK_BASE = 0x700000000000ull;
  static constexpr u64 HEAP_BASE = 0x600000000000ull;
  u8* stack = nullptr;
  u8* heap = nullptr;
  u64 heapBrk = 0;

  ~VM() {
    if (stack)
      munmap(stack, STACK_SIZE);
    if (heap)
      munmap(heap, HEAP_SIZE);
  }

  u8* map(u64 addr, u64 len) {
    if (addr >= STACK_BASE && len <= STACK_SIZE && addr - STACK_BASE <= STACK_SIZE - len)
      return &stack[addr - STACK_BASE];
    if (addr >= HEAP_BASE && len <= HEAP_SIZE && addr - HEAP_BASE <= HEAP_SIZE - len)
      return &heap[addr - HEAP_BASE];
    for (Seg& s : segs) {
      u64 sz = s.end - s.va;
      if (addr >= s.va && len <= sz && addr - s.va <= sz - len)
        return &s.data[addr - s.va];
    }
    fprintf(stderr, "bpfrun: fault at 0x%llx (len %llu)\n", (unsigned long long)addr, (unsigned long long)len);
    std::exit(139);
  }

  u64 load(u64 addr, u32 sz, bool sgn) {
    u8* p = map(addr, sz);
    switch (sz) {
    case 1: return sgn ? (u64)(i64)(i8)*p : (u64)*p;
    case 2: return sgn ? (u64)(i64)(i16)rd16(p, be) : (u64)rd16(p, be);
    case 4: return sgn ? (u64)(i64)(i32)rd32(p, be) : (u64)rd32(p, be);
    case 8: return rd64(p, be);
    default: std::exit(139);
    }
  }
  void store(u64 addr, u32 sz, u64 v) {
    u8* p = map(addr, sz);
    switch (sz) {
    case 1: *p = (u8)v; break;
    case 2: wr16(p, (u16)v, be); break;
    case 4: wr32(p, (u32)v, be); break;
    case 8: wr64(p, v, be); break;
    default: std::exit(139);
    }
  }

  i64 helper(i32 id, u64 r1, u64 r2, u64 r3, u64 r4, u64 r5) {
    switch (id) {
    case 56: {  // NR_OPENAT
      const char* p = (const char*)map(r2, 1);
      if (exePath && strcmp(p, "/proc/self/exe") == 0)
        p = exePath;
      int dfd = (int)r1 == -100 ? AT_FDCWD : (int)r1;
      int fd = openat(dfd, p, (int)r3, (mode_t)r4);
      return fd < 0 ? -errno : fd;
    }
    case 57: {  // NR_CLOSE
      int rc = close((int)r1);
      return rc < 0 ? -errno : 0;
    }
    case 59: {  // NR_PIPE2
      int fd[2];
      u8* p = map(r1, sizeof(fd));
      if (pipe2(fd, (int)r2) < 0)
        return -errno;
      wr32(p, (u32)fd[0], be);
      wr32(p + sizeof(fd[0]), (u32)fd[1], be);
      return 0;
    }
    case 63: {  // NR_READ
      u8 tmp = 0;
      ssize_t n = read((int)r1, r3 ? map(r2, r3) : &tmp, (size_t)r3);
      return n < 0 ? -errno : (i64)n;
    }
    case 64: {  // NR_WRITE
      u8 tmp = 0;
      ssize_t n = write((int)r1, r3 ? map(r2, r3) : &tmp, (size_t)r3);
      return n < 0 ? -errno : (i64)n;
    }
    case 93:  // NR_EXIT
    case 94:  // NR_EXIT_GROUP
      std::exit((int)(r1 & 255));
    case 129:  // NR_KILL
      std::exit(134);
    case 172:  // NR_GETPID
      return 1;
    case 215:  // NR_MUNMAP
      return r1 & 4095 ? -EINVAL : 0;
    case 226:  // NR_MPROTECT, on the heap's pages of the host
      if (r1 & 4095)
        return -EINVAL;
      return mprotect(map(r1, r2), (size_t)r2, (int)r3) < 0 ? -errno : 0;
    case 222: {  // NR_MMAP (r1=addr, r2=len, r3=prot, r4=flags, r5=fd)
      if (r2 > HEAP_SIZE - heapBrk)
        return -12;  // ENOMEM
      u64 sz = (r2 + 4095) & ~4095ull;
      if (sz < r2 || sz > HEAP_SIZE - heapBrk)
        return -12;  // ENOMEM
      u64 a = HEAP_BASE + heapBrk;
      memset(&heap[heapBrk], 0, (size_t)sz);
      if ((i32)r5 >= 0) {
        ssize_t n = pread((int)r5, &heap[heapBrk], (size_t)r2, 0);
        if (n < 0)
          return -errno;
      }
      heapBrk += sz;
      return (i64)a;
    }
    default: return -38;  // ENOSYS
    }
  }

  int run(u64 entry, int gargc, char** gargv) {
    stack = (u8*)mmap(nullptr, STACK_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    heap = (u8*)mmap(nullptr, HEAP_SIZE, PROT_READ | PROT_WRITE, MAP_PRIVATE | MAP_ANONYMOUS, -1, 0);
    if (stack == MAP_FAILED || heap == MAP_FAILED) {
      perror("bpfrun: mmap");
      return 2;
    }
    u64 r[11] = {};
    // Lay out guest argc/argv at the start of heap so main(argc, argv) works
    std::vector<u64> argPtrs((size_t)gargc + 1, 0);
    for (int k = 0; k < gargc; k++) {
      size_t n = strlen(gargv[k]) + 1;
      argPtrs[(size_t)k] = HEAP_BASE + heapBrk;
      memcpy(&heap[heapBrk], gargv[k], n);
      heapBrk += n;
    }
    heapBrk = (heapBrk + 7) & ~7ull;
    u64 argvVa = HEAP_BASE + heapBrk;
    for (int k = 0; k <= gargc; k++) {
      wr64(&heap[heapBrk], argPtrs[(size_t)k], be);
      heapBrk += 8;
    }
    heapBrk = (heapBrk + 4095) & ~4095ull;
    r[1] = (u64)gargc;
    r[2] = argvVa;
    struct Frame {
      u64 pc;
      u64 r6, r7, r8, r9, r10;
    };
    std::vector<Frame> callStack;
    r[10] = STACK_BASE + STACK_SIZE - FRAME_SZ;
    store(r[10], 8, 0);
    u64 pc = entry;

    auto szOf = [](u8 opc) -> u32 {
      switch (opc & 0x18) {
      case 0x10: return 1;
      case 0x08: return 2;
      case 0x00: return 4;
      default: return 8;
      }
    };

    // Cache the primary code segment containing entry for fast instruction fetch.
    u64 textVa = 0, textSz = 0;
    const u8* textPtr = nullptr;
    for (const Seg& s : segs)
      if (entry >= s.va && entry < s.end) {
        textVa = s.va;
        textSz = s.end - s.va;
        textPtr = s.data.data();
        break;
      }

    for (;;) {
      const u8* ip = (textPtr && pc >= textVa && textSz >= 8 && pc - textVa <= textSz - 8)
                         ? &textPtr[pc - textVa]
                         : map(pc, 8);
      u8 opc = ip[0];
      u8 dst = be ? (ip[1] >> 4) : (ip[1] & 15);
      u8 src = be ? (ip[1] & 15) : (ip[1] >> 4);
      if (dst >= 11 || src >= 11) {
        fprintf(stderr, "bpfrun: invalid register dst=%u src=%u at 0x%llx\n", dst, src, (unsigned long long)pc);
        return 132;
      }
      i16 off = (i16)rd16(ip + 2, be);
      i32 imm = (i32)rd32(ip + 4, be);
      pc += 8;

      u8 cls = opc & 7;
      if (opc == 0x18) {  // LDDW
        u8* ip2 = map(pc, 8);
        u32 hi = rd32(ip2 + 4, be);
        pc += 8;
        r[dst] = ((u64)hi << 32) | (u32)imm;
        continue;
      }
      if (cls == 1) {  // BPF_LDX
        bool sgn = (opc & 0xe0) == 0x80;
        r[dst] = load((u64)((i64)r[src] + off), szOf(opc), sgn);
        continue;
      }
      if (cls == 2) {  // BPF_ST
        store((u64)((i64)r[dst] + off), szOf(opc), (u64)(i64)imm);
        continue;
      }
      if (cls == 3) {  // BPF_STX (including RFC 9669 BPF_ATOMIC 0xc3/0xdb)
        if ((opc & 0xe0) == 0xc0) {
          u32 sz = szOf(opc);
          u64 addr = (u64)((i64)r[dst] + off);
          u64 old = load(addr, sz, false);
          u64 val = sz == 4 ? (u32)r[src] : r[src];
          u64 nw = old;
          bool fetch = (imm & 1) != 0;
          switch (imm & ~1) {
          case 0x00: nw = old + val; break;
          case 0x40: nw = old | val; break;
          case 0x50: nw = old & val; break;
          case 0xa0: nw = old ^ val; break;
          case 0xe0: nw = val; fetch = true; break;  // XCHG
          case 0xf0: {  // CMPXCHG: compare against r0
            u64 cmp = sz == 4 ? (u32)r[0] : r[0];
            if (old == cmp)
              store(addr, sz, val);
            r[0] = sz == 4 ? (u32)old : old;
            continue;
          }
          default: fprintf(stderr, "bpfrun: unknown atomic 0x%x\n", imm); return 132;
          }
          store(addr, sz, sz == 4 ? (u32)nw : nw);
          if (fetch)
            r[src] = sz == 4 ? (u32)old : old;
          continue;
        }
        store((u64)((i64)r[dst] + off), szOf(opc), r[src]);
        continue;
      }
      if (cls == 4 || cls == 7) {  // BPF_ALU / BPF_ALU64
        bool w64 = cls == 7;
        u8 op = opc & 0xf0;
        bool isX = (opc & 8) != 0;
        if (op == 0xd0) {  // END / BSWAP
          bool swap = w64 || (be ? !isX : isX);
          u64 v = r[dst];
          if (imm == 16)
            r[dst] = swap ? (u64)__builtin_bswap16((u16)v) : (u16)v;
          else if (imm == 32)
            r[dst] = swap ? (u64)__builtin_bswap32((u32)v) : (u32)v;
          else if (imm == 64)
            r[dst] = swap ? __builtin_bswap64(v) : v;
          continue;
        }
        if (op == 0xb0 && isX && off) {  // MOVSX (ISA v4)
          u64 s = r[src];
          u64 v = off == 8 ? (u64)(i64)(i8)s : off == 16 ? (u64)(i64)(i16)s : (u64)(i64)(i32)s;
          r[dst] = w64 ? v : (u32)v;
          continue;
        }
        if (w64) {
          u64 a = r[dst], b = isX ? r[src] : (u64)(i64)imm;
          switch (op) {
          case 0x00: r[dst] = a + b; break;
          case 0x10: r[dst] = a - b; break;
          case 0x20: r[dst] = a * b; break;
          case 0x30:
            if (!b)
              r[dst] = 0;
            else if (off == 1)
              r[dst] = ((i64)a == INT64_MIN && (i64)b == -1) ? (u64)INT64_MIN : (u64)((i64)a / (i64)b);
            else
              r[dst] = a / b;
            break;
          case 0x40: r[dst] = a | b; break;
          case 0x50: r[dst] = a & b; break;
          case 0x60: r[dst] = a << (b & 63); break;
          case 0x70: r[dst] = a >> (b & 63); break;
          case 0x80: r[dst] = 0ull - a; break;
          case 0x90:
            if (!b)
              r[dst] = a;
            else if (off == 1)
              r[dst] = ((i64)a == INT64_MIN && (i64)b == -1) ? 0 : (u64)((i64)a % (i64)b);
            else
              r[dst] = a % b;
            break;
          case 0xa0: r[dst] = a ^ b; break;
          case 0xb0: r[dst] = b; break;
          case 0xc0: r[dst] = (u64)((i64)a >> (b & 63)); break;
          default: fprintf(stderr, "bpfrun: unknown alu64 0x%02x\n", opc); return 132;
          }
        } else {
          u32 a = (u32)r[dst], b = isX ? (u32)r[src] : (u32)imm;
          switch (op) {
          case 0x00: r[dst] = (u32)(a + b); break;
          case 0x10: r[dst] = (u32)(a - b); break;
          case 0x20: r[dst] = (u32)(a * b); break;
          case 0x30:
            if (!b)
              r[dst] = 0;
            else if (off == 1)
              r[dst] = ((i32)a == INT32_MIN && (i32)b == -1) ? (u32)INT32_MIN : (u32)((i32)a / (i32)b);
            else
              r[dst] = a / b;
            break;
          case 0x40: r[dst] = a | b; break;
          case 0x50: r[dst] = a & b; break;
          case 0x60: r[dst] = a << (b & 31); break;
          case 0x70: r[dst] = a >> (b & 31); break;
          case 0x80: r[dst] = (u32)(0u - a); break;
          case 0x90:
            if (!b)
              r[dst] = a;
            else if (off == 1)
              r[dst] = ((i32)a == INT32_MIN && (i32)b == -1) ? 0 : (u32)((i32)a % (i32)b);
            else
              r[dst] = a % b;
            break;
          case 0xa0: r[dst] = a ^ b; break;
          case 0xb0: r[dst] = b; break;
          case 0xc0: r[dst] = (u32)((i32)a >> (b & 31)); break;
          default: fprintf(stderr, "bpfrun: unknown alu32 0x%02x\n", opc); return 132;
          }
        }
        continue;
      }
      if (cls == 5 || cls == 6) {  // BPF_JMP / BPF_JMP32
        u8 op = opc & 0xf0;
        if (opc == 0x05) {  // JA
          pc = (u64)((i64)pc + (i64)off * 8);
          continue;
        }
        if (opc == 0x06) {  // JAL (v4)
          pc = (u64)((i64)pc + (i64)imm * 8);
          continue;
        }
        if (opc == 0x85) {  // CALL
          if (src == 1) {
            if (callStack.size() + 1 >= MAX_DEPTH) {
              fprintf(stderr, "bpfrun: call stack overflow\n");
              return 139;
            }
            callStack.push_back(Frame{pc, r[6], r[7], r[8], r[9], r[10]});
            r[10] -= FRAME_SZ;
            store(r[10], 8, pc);
            pc = (u64)((i64)pc + (i64)imm * 8);
          } else {
            r[0] = (u64)helper(imm, r[1], r[2], r[3], r[4], r[5]);
          }
          continue;
        }
        if (opc == 0x8d) {  // CALLX
          if (callStack.size() + 1 >= MAX_DEPTH) {
            fprintf(stderr, "bpfrun: call stack overflow\n");
            return 139;
          }
          callStack.push_back(Frame{pc, r[6], r[7], r[8], r[9], r[10]});
          r[10] -= FRAME_SZ;
          store(r[10], 8, pc);
          pc = r[dst];
          continue;
        }
        if (opc == 0x95) {  // EXIT
          if (callStack.empty())
            return (int)(r[0] & 255);
          Frame f = callStack.back();
          callStack.pop_back();
          pc = f.pc;
          r[6] = f.r6;
          r[7] = f.r7;
          r[8] = f.r8;
          r[9] = f.r9;
          r[10] = f.r10;
          continue;
        }
        bool isX = (opc & 8) != 0;
        bool take = false;
        if (cls == 5) {
          u64 a = r[dst], b = isX ? r[src] : (u64)(i64)imm;
          switch (op) {
          case 0x10: take = a == b; break;
          case 0x20: take = a > b; break;
          case 0x30: take = a >= b; break;
          case 0x40: take = (a & b) != 0; break;
          case 0x50: take = a != b; break;
          case 0x60: take = (i64)a > (i64)b; break;
          case 0x70: take = (i64)a >= (i64)b; break;
          case 0xa0: take = a < b; break;
          case 0xb0: take = a <= b; break;
          case 0xc0: take = (i64)a < (i64)b; break;
          case 0xd0: take = (i64)a <= (i64)b; break;
          default: fprintf(stderr, "bpfrun: unknown jmp 0x%02x\n", opc); return 132;
          }
        } else {
          u32 a = (u32)r[dst], b = isX ? (u32)r[src] : (u32)imm;
          switch (op) {
          case 0x10: take = a == b; break;
          case 0x20: take = a > b; break;
          case 0x30: take = a >= b; break;
          case 0x40: take = (a & b) != 0; break;
          case 0x50: take = a != b; break;
          case 0x60: take = (i32)a > (i32)b; break;
          case 0x70: take = (i32)a >= (i32)b; break;
          case 0xa0: take = a < b; break;
          case 0xb0: take = a <= b; break;
          case 0xc0: take = (i32)a < (i32)b; break;
          case 0xd0: take = (i32)a <= (i32)b; break;
          default: fprintf(stderr, "bpfrun: unknown jmp32 0x%02x\n", opc); return 132;
          }
        }
        if (take)
          pc = (u64)((i64)pc + (i64)off * 8);
        continue;
      }
      fprintf(stderr, "bpfrun: unknown opcode 0x%02x at 0x%llx\n", opc, (unsigned long long)(pc - 8));
      return 132;
    }
  }
};

int main(int argc, char** argv) {
  int a = 1;
  if (argc > 3 && strcmp(argv[1], "-t") == 0) {
    int sec = atoi(argv[2]);
    if (sec > 0)
      alarm((unsigned)sec);
    a = 3;
  }
  if (a >= argc) {
    fprintf(stderr, "usage: bpfrun [-t seconds] prog.elf\n");
    return 2;
  }
  FILE* fp = fopen(argv[a], "rb");
  if (!fp) {
    perror(argv[a]);
    return 2;
  }
  fseek(fp, 0, SEEK_END);
  long sz = ftell(fp);
  fseek(fp, 0, SEEK_SET);
  std::vector<u8> img((size_t)sz);
  if (fread(img.data(), 1, (size_t)sz, fp) != (size_t)sz) {
    fclose(fp);
    return 2;
  }
  fclose(fp);
  if (img.size() < 64 || memcmp(img.data(), "\x7f""ELF", 4) != 0 || img[4] != 2) {
    fprintf(stderr, "bpfrun: not an ELF64 file\n");
    return 2;
  }
  VM vm;
  vm.be = img[5] == 2;
  vm.exePath = argv[a];
  u16 mach = rd16(&img[18], vm.be);
  if (mach != 247) {
    fprintf(stderr, "bpfrun: not EM_BPF (e_machine=%u)\n", mach);
    return 2;
  }
  u64 entry = rd64(&img[24], vm.be);
  u64 phoff = rd64(&img[32], vm.be);
  u16 phent = rd16(&img[54], vm.be);
  u16 phnum = rd16(&img[56], vm.be);
  for (u16 k = 0; k < phnum; k++) {
    const u8* ph = &img[(size_t)(phoff + (u64)k * phent)];
    if (rd32(ph, vm.be) != 1)  // PT_LOAD
      continue;
    u64 off = rd64(ph + 8, vm.be);
    u64 va = rd64(ph + 16, vm.be);
    u64 filesz = rd64(ph + 32, vm.be);
    u64 memsz = rd64(ph + 40, vm.be);
    u64 end = (va + memsz + 4095) & ~4095ull;
    Seg s{va, end, std::vector<u8>((size_t)(end - va), 0)};
    if (filesz)
      memcpy(s.data.data(), &img[(size_t)off], (size_t)filesz);
    vm.segs.push_back(std::move(s));
  }
  return vm.run(entry, argc - a, argv + a);
}
