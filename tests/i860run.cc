// rivr - user-mode runner of static Linux/i860 ELF32 programs on a 64-bit
// little endian Linux host: the instructions of the i860 64-Bit
// Microprocessor Programmer's Reference (Intel 240329), with the pipelines
// and dual-instruction mode as documented there. What the manual leaves
// undefined ends the program with a message: an undefined pipeline stage as an operand, a control
// transfer in a delay slot, misaligned data and pairs. Floating point is IEEE's
// like that of the port's kernel, which completes the trapping cases.
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <cerrno>
#include <cmath>
#include <csignal>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <ctime>
#include <elf.h>
#include <fcntl.h>
#include <string_view>
#include <sys/mman.h>
#include <sys/stat.h>
#include <sys/statfs.h>
#include <sys/syscall.h>
#include <sys/wait.h>
#include <unistd.h>
#include <vector>

static constexpr uint64_t SPACE = 1ull << 32;
static constexpr uint32_t PAGE = 4096, STACK_TOP = 0x7fff0000, STACK_SIZE = 8 << 20;

struct Cpu {
  uint8_t* base;  // the program's address space
  uint32_t r[32] = {}, f[32] = {};
  uint32_t pc = 0, sc = 0, mapNext = 0x40000000;
  bool cc = false, lcc = false;
  const char* path;

  // a pipeline stage: a result in its precision, or nothing defined
  struct Stage {
    double v = 0;
    uint64_t bits = 0;
    bool dbl = false, undef = false;
  };
  Stage A[3], M[3], G;
  bool mdbl = false;  // the multiplier pipeline has the two stages of double precision
  Stage kr, ki, t;

  bool dual = false;
  int enter = 0, leave = 0;  // instructions until dual, pairs until single mode

  [[noreturn]] void die(const char* what, uint32_t at) {
    fflush(stdout);
    fprintf(stderr, "i860run: %s at 0x%08x (0x%08x)\n", what, at, *(uint32_t*)(base + (at & ~3u)));
    _exit(127);
  }

  template <class T>
  T& mem(uint32_t a, uint32_t at) {
    if (a & (sizeof(T) - 1))
      die("misaligned access", at);
    return *(T*)(base + a);
  }

  void setR(uint32_t n, uint32_t v) {
    if (n)
      r[n] = v;
  }
  void setF(uint32_t n, uint32_t v) {
    if (n > 1)
      f[n] = v;
  }
  uint64_t f64bits(uint32_t n) { return f[n & ~1u] | (uint64_t)f[n | 1] << 32; }
  void setF64(uint32_t n, uint64_t v) {
    setF(n & ~1u, (uint32_t)v);
    setF(n | 1, (uint32_t)(v >> 32));
  }
  static double asF64(uint64_t v) {
    double d;
    memcpy(&d, &v, 8);
    return d;
  }
  static float asF32(uint32_t v) {
    float d;
    memcpy(&d, &v, 4);
    return d;
  }
  // a register as an operand of a float operation, a result as a stage
  Stage src(uint32_t n, bool dbl) {
    Stage s;
    s.dbl = dbl;
    s.bits = dbl ? f64bits(n) : f[n];
    s.v = dbl ? asF64(s.bits) : asF32((uint32_t)s.bits);
    return s;
  }
  static Stage result(double v, bool dbl) {
    Stage s;
    s.dbl = dbl;
    if (dbl)
      memcpy(&s.bits, &v, 8);
    else {
      float x = (float)v;
      memcpy(&s.bits, &x, 4);
      v = x;
    }
    s.v = v;
    return s;
  }
  static Stage undefined() {
    Stage s = result(NAN, true);
    s.undef = true;
    return s;
  }
  void store(uint32_t n, const Stage& s) {
    if (s.dbl)
      setF64(n, s.bits);
    else
      setF(n, (uint32_t)s.bits);
  }
  double use(const Stage& s, uint32_t at) {
    if (s.undef)
      die("undefined pipeline stage used", at);
    return s.v;
  }

  // --- floating-point unit (chapter 6) ---
  // sums and products of single operands in the precision of the result, rounded once
  static Stage add(double a, double b, bool sdbl, bool rdbl) {
    return !sdbl && !rdbl ? result((float)a + (float)b, false) : result(a + b, rdbl);
  }
  static Stage mul(double a, double b, bool sdbl, bool rdbl) {
    return !sdbl && !rdbl ? result((float)a * (float)b, false) : result(a * b, rdbl);
  }
  static Stage toInt(double v) {
    int32_t i = v != v ? 0 : v >= 2147483647.0 ? 2147483647
                         : v <= -2147483648.0  ? INT32_MIN
                                               : (int32_t)v;
    Stage s;
    s.dbl = true;
    s.bits = (uint32_t)i;
    s.v = asF64(s.bits);
    return s;
  }
  Stage lastM() { return M[mdbl ? 1 : 2]; }
  // the first stage of a pipeline taken, the others advanced (6.2.4, 6.3: the
  // multiplier's length changes with the precision of its operands)
  void pushA(const Stage& s) {
    A[2] = A[1];
    A[1] = A[0];
    A[0] = s;
  }
  void pushM(const Stage& s, bool dbl) {
    M[2] = mdbl && !dbl ? result(0, s.dbl) : M[1];
    M[1] = M[0];
    M[0] = s;
    mdbl = dbl;
  }
  void scalarA(uint32_t d, const Stage& s) {
    A[0] = A[1] = undefined();
    A[2] = s;
    store(d, s);
  }
  void scalarM(uint32_t d, const Stage& s, bool dbl) {
    M[0] = M[1] = M[2] = undefined();
    mdbl = dbl;
    M[dbl ? 1 : 2] = s;
    store(d, s);
  }

  void execDual(uint32_t w, uint32_t at) {
    const bool sd = w >> 8 & 1, rd = w >> 7 & 1, sub = w >> 4 & 1;
    const uint32_t k = w & 15, s1 = w >> 11 & 31, s2 = w >> 21 & 31, d = w >> 16 & 31;
    if (!(w >> 10 & 1))
      die("pfmam and pfmsm are not implemented", at);
    const Stage m = lastM(), a = A[2];
    // the sources see the result stored now (6.2.3)
    store(d, a);
    const Stage x = src(s1, sd), y = src(s2, sd), ax = src(s1, rd), ay = src(s2, rd), told = t;
    Stage &K = k & 4 ? ki : kr, m1, m2, a1, a2;
    if (k < 8) {
      if (k & 1)
        K = x;
      m1 = K, m2 = y;
      a1 = k & 1 ? told : ax;
      a2 = k & 2 ? a : m;
    } else if (k & 1) {
      m1 = x, m2 = y;
      a1 = k == 9 ? a : told;
      a2 = k == 11 || k == 15 ? a : m;
    } else {
      m1 = K, m2 = a;
      a1 = ax, a2 = ay;
    }
    if (k == 2 || k == 3 || k == 6 || k == 7 || k == 8 || k == 11 || k == 12)
      t = m;
    // an undefined stage may go in for a result that nothing takes: it stays undefined
    if (m1.undef || m2.undef)
      pushM(undefined(), sd);
    else
      pushM(mul(m1.v, m2.v, sd, rd), sd);
    if (a1.undef || a2.undef)
      pushA(undefined());
    else
      pushA(add(a1.v, sub ? -a2.v : a2.v, rd, rd));
  }

  void execFp(uint32_t w, uint32_t at) {
    const uint32_t op = w & 127, s1 = w >> 11 & 31, s2 = w >> 21 & 31, d = w >> 16 & 31;
    const bool sd = w >> 8 & 1, rd = w >> 7 & 1, pipe = w >> 10 & 1;
    if ((sd && ((s1 | s2) & 1)) || (rd && op < 0x32 && (d & 1)))
      die("odd register of a pair", at);
    if (op < 0x20) {
      execDual(w, at);
      return;
    }
    switch (op) {
    case 0x20:  // fmul
      if (pipe) {
        store(d, lastM());
        pushM(mul(use(src(s1, sd), at), src(s2, sd).v, sd, rd), sd);
      } else
        scalarM(d, mul(src(s1, sd).v, src(s2, sd).v, sd, rd), sd);
      return;
    case 0x21: {  // fmlow.dd: the low 53 bits of the significands' product, bit 53 its top one, the others undefined
      auto sig = [](uint64_t v) { return (v & ((1ull << 52) - 1)) | (uint64_t)((v >> 52 & 0x7ff) != 0) << 52; };
      unsigned __int128 p = (unsigned __int128)sig(f64bits(s1)) * sig(f64bits(s2));
      Stage s;
      s.dbl = true;
      s.bits = ((uint64_t)p & ((1ull << 53) - 1)) | (uint64_t)(p >> 105 & 1) << 53 | 0x2ababull << 54;
      s.v = asF64(s.bits);
      scalarM(d, s, true);
      return;
    }
    case 0x30:  // fadd
    case 0x31: {
      auto sum = [&] {
        double a = src(s1, sd).v, b = src(s2, sd).v;
        // double to single only with f0 as the other operand (6.4.1)
        if (sd && !rd && s1 > 1 && s2 > 1)
          die("fadd.ds without f0", at);
        return add(a, op == 0x31 ? -b : b, sd, rd);
      };
      if (pipe) {
        store(d, A[2]);
        pushA(sum());
      } else
        scalarA(d, sum());
      return;
    }
    case 0x33:  // famov (of the manual's later editions): a move or conversion through the adder
      if (pipe) {
        store(d, A[2]);
        pushA(result(src(s1, sd).v, rd));
      } else
        scalarA(d, result(src(s1, sd).v, rd));
      return;
    case 0x32:  // fix, ftrunc
    case 0x3a: {
      if (!rd)
        die("fix without a double result", at);
      auto conv = [&] { double v = src(s1, sd).v; return toInt(op == 0x32 ? nearbyint(v) : trunc(v)); };
      if (pipe) {
        store(d, A[2]);
        pushA(conv());
      } else
        scalarA(d, conv());
      return;
    }
    case 0x34:    // pfgt, pfle
    case 0x35: {  // pfeq
      if (!pipe)
        die("scalar compare", at);
      store(d, A[2]);
      const double a = src(s1, sd).v, b = src(s2, sd).v;
      cc = op == 0x35 ? a == b : rd ? !(a <= b)
                                    : a > b;
      pushA(undefined());
      return;
    }
    case 0x40: setR(d, f[s1]); return;  // fxfr
    case 0x49:                          // fiadd, fisub, fzchkl, fzchks
    case 0x4d:
    case 0x57:
    case 0x5f: {
      if (pipe)
        store(d, G);
      const uint64_t a = sd ? f64bits(s1) : f[s1], b = sd ? f64bits(s2) : f[s2];
      Stage s;
      s.dbl = rd;
      if (op == 0x49)
        s.bits = a + b;
      else if (op == 0x4d)
        s.bits = a - b;
      else
        for (uint32_t n = op == 0x57 ? 32 : 16, k = 0; k < 64; k += n) {
          const uint64_t m = (1ull << n) - 1, x = a >> k & m, y = b >> k & m;
          s.bits |= (x < y ? x : y) << k;
        }
      if (!rd)
        s.bits = (uint32_t)s.bits;
      s.v = rd ? asF64(s.bits) : asF32((uint32_t)s.bits);
      G = s;
      if (!pipe)
        store(d, s);
      return;
    }
    default: die("unknown floating-point instruction", at);
    }
  }

  // --- core unit (chapter 5) ---
  enum Flow { NEXT,     // go on
              DELAYED,  // to dest after the next instruction or pair
              NOW,      // to dest
              SKIP };   // past the next instruction or pair
  uint32_t dest = 0;

  Flow execCore(uint32_t w, uint32_t at) {
    const uint32_t op = w >> 26, s2 = w >> 21 & 31, d = w >> 16 & 31, s1 = w >> 11 & 31;
    const uint32_t simm = (uint32_t)(int16_t)w, zimm = w & 0xffff;
    const bool immediate = op & 1;
    switch (op) {
    case 0x00:  // ld.b, ld.s, ld.l
    case 0x01:
    case 0x04:
    case 0x05: {
      const uint32_t size = op < 4 ? 1 : w & 1 ? 4
                                               : 2,
                     a = r[s2] + (immediate ? simm & (size == 1 ? ~0u : ~1u) : r[s1]);
      setR(d, size == 1 ? (uint32_t)mem<int8_t>(a, at) : size == 2 ? (uint32_t)mem<int16_t>(a, at)
                                                                   : mem<uint32_t>(a, at));
      return NEXT;
    }
    case 0x02: setF(d, r[s1]); return NEXT;  // ixfr
    case 0x03:                               // st.b, st.s, st.l
    case 0x07: {
      const uint32_t off = (uint32_t)(int16_t)(d << 11 | (w & 0x7ff)), v = r[s1];
      if (op == 0x03)
        mem<uint8_t>(r[s2] + off, at) = (uint8_t)v;
      else if (w & 1)
        mem<uint32_t>(r[s2] + (off & ~1u), at) = v;
      else
        mem<uint16_t>(r[s2] + off, at) = (uint16_t)v;
      return NEXT;
    }
    case 0x08:  // fld, fst
    case 0x09:
    case 0x0a:
    case 0x0b: {
      const uint32_t n = w & 2 ? 1 : w & 4 ? 4
                                           : 2,
                     a = r[s2] + (immediate ? simm & (n == 1 ? ~3u : ~7u) : r[s1]);
      if (a & (4 * n - 1))
        die("misaligned access", at);
      if (d & (n - 1))
        die("odd register of a pair", at);
      for (uint32_t k = 0; k < n; k++)
        if (op < 0x0a)
          setF(d + k, mem<uint32_t>(a + 4 * k, at));
        else
          mem<uint32_t>(a + 4 * k, at) = f[d + k];
      if (w & 1)
        setR(s2, a);
      return NEXT;
    }
    case 0x0c: setR(d, 0); return NEXT;  // ld.c
    case 0x0d:                           // flush
    case 0x0e: return NEXT;              // st.c
    case 0x10:
      dest = r[s1];
      return DELAYED;  // bri
    case 0x11: r[16] = (uint32_t)systemCall(); return NEXT;
    case 0x13:
      switch (w & 31) {
      case 1:  // lock, unlock
      case 7: return NEXT;
      case 2:  // calli
        dest = r[s1];
        r[1] = at + 8;
        return DELAYED;
      default: die("unknown core instruction", at);
      }
    case 0x14:  // btne, bte
    case 0x15:
    case 0x16:
    case 0x17:
      dest = at + 4 + 4 * (uint32_t)(int16_t)(d << 11 | (w & 0x7ff));
      return ((immediate ? s1 : r[s1]) == r[s2]) == (op >= 0x16) ? NOW : NEXT;
    case 0x1a:  // br, call, bc, bc.t, bnc, bnc.t
    case 0x1b:
    case 0x1c:
    case 0x1d:
    case 0x1e:
    case 0x1f:
      dest = at + 4 + (uint32_t)((int32_t)(w << 6) >> 4);
      if (op == 0x1b)
        r[1] = at + 8;
      return op < 0x1c ? DELAYED : cc == (op < 0x1e) ? (immediate ? DELAYED : NOW)
                               : immediate           ? SKIP
                                                     : NEXT;
    case 0x20:  // addu, subu, adds, subs
    case 0x21:
    case 0x22:
    case 0x23:
    case 0x24:
    case 0x25:
    case 0x26:
    case 0x27: {
      const uint32_t a = immediate ? simm : r[s1], b = r[s2];
      const bool sub = op & 2, sign = op & 4;
      cc = sign ? (sub ? (int32_t)b > (int32_t)a : (int64_t)(int32_t)b < -(int64_t)(int32_t)a)
                : (sub ? b <= a : ((uint64_t)a + b) >> 32 != 0);
      setR(d, sub ? a - b : a + b);
      return NEXT;
    }
    case 0x28:  // shl
    case 0x29: setR(d, r[s2] << ((immediate ? zimm : r[s1]) & 31)); return NEXT;
    case 0x2a:  // shr
    case 0x2b:
      sc = (immediate ? zimm : r[s1]) & 31;
      setR(d, r[s2] >> sc);
      return NEXT;
    case 0x2c: setR(d, (uint32_t)(((uint64_t)r[s1] << 32 | r[s2]) >> sc)); return NEXT;  // shrd
    case 0x2d: {                                                                         // bla
      const bool next = (int64_t)(int32_t)r[s2] >= -(int64_t)(int32_t)r[s1], taken = lcc;
      dest = at + 4 + 4 * (uint32_t)(int16_t)(d << 11 | (w & 0x7ff));
      setR(s2, r[s1] + r[s2]);
      lcc = next;
      if (!taken)
        dest = 0;
      return DELAYED;
    }
    case 0x2e:  // shra
    case 0x2f: setR(d, (uint32_t)((int32_t)r[s2] >> ((immediate ? zimm : r[s1]) & 31))); return NEXT;
    default: break;
    }
    if (op < 0x30 || (op & 3) == 2)
      die("unknown core instruction", at);
    const uint32_t a = op & 2 ? zimm << 16 : immediate ? zimm
                                                       : r[s1],
                   b = r[s2];
    const uint32_t v = op < 0x34 ? a & b : op < 0x38 ? ~a & b
                                       : op < 0x3c   ? a | b
                                                     : a ^ b;
    cc = !v;
    setR(d, v);
    return NEXT;
  }

  static bool isFp(uint32_t w) { return w >> 26 == 0x12; }

  // the instruction or pair at pc; its length goes to size
  Flow step(uint32_t& size) {
    const uint32_t w = *(uint32_t*)(base + pc);
    if (!dual) {
      size = 4;
      Flow fl = NEXT;
      if (isFp(w)) {
        if (w >> 9 & 1 && !enter) {
          if (pc & 7)
            die("misaligned pair", pc);
          enter = 2;
        }
        execFp(w, pc);
      } else
        fl = execCore(w, pc);
      if (enter && !--enter)
        dual = true;
      return fl;
    }
    size = 8;
    if (pc & 7)
      die("misaligned pair", pc);
    const uint32_t c = *(uint32_t*)(base + pc + 4), op = w & 127;
    const bool fnop = (w & ~0x200u) == 0xb0000000;
    if ((!isFp(w) && !fnop) || isFp(c))
      die("not a pair", pc);
    // the core half first where it uses the old CC or register (6.8.1)
    const bool coreFirst = !fnop && (op == 0x40 || op == 0x34 || op == 0x35);
    Flow fl = NEXT;
    if (coreFirst) {
      fl = execCore(c, pc + 4);
      execFp(w, pc);
    } else {
      if (!fnop)
        execFp(w, pc);
      fl = execCore(c, pc + 4);
    }
    if (!(w >> 9 & 1) && !leave) {
      if (fl != NEXT)
        die("dual mode left by a control transfer", pc);
      leave = 2;
    }
    if (leave && !--leave)
      dual = false;
    return fl;
  }

  void run() {
    for (;;) {
      uint32_t size;
      const Flow fl = step(size);
      switch (fl) {
      case NEXT: pc += size; break;
      case NOW: pc = dest; break;
      case SKIP: pc += 2 * size; break;
      case DELAYED: {
        const uint32_t to = dest;
        pc += size;
        if (step(size) != NEXT)
          die("control transfer in a delay slot", pc);
        // a bla without LCC goes on
        pc = to ? to : pc + size;
        break;
      }
      }
    }
  }

  // --- Linux: the asm-generic table for 32 bits (number in r28, arguments from r16) ---
  template <class T>
  T* ptr(uint32_t a) { return a ? (T*)(base + a) : nullptr; }
  static uint32_t pages(uint32_t n) { return (n + PAGE - 1) & ~(PAGE - 1); }

  struct Time32 {
    int32_t sec, nsec;
    timespec wide() const { return {sec, nsec}; }
  };

  long mapMemory(uint32_t a, uint32_t len, int prot, int flags, int fd, uint32_t pgoff) {
    if (!len)
      return -EINVAL;
    len = pages(len);
    if (!(flags & MAP_FIXED)) {
      a = mapNext;
      if (len > STACK_TOP - STACK_SIZE - mapNext)
        return -ENOMEM;
      mapNext += len;
    }
    void* p = mmap(base + a, len, prot & ~PROT_EXEC, flags | MAP_FIXED, fd, (off_t)pgoff * PAGE);
    return p == MAP_FAILED ? -errno : (long)a;
  }

  long systemCall() {
    const uint32_t* a = r + 16;
    auto host = [](long v) { return v < 0 ? (long)-errno : v; };
    auto raw = [&](long nr) { return host(syscall(nr, (int)a[0], ptr<void>(a[1]), a[2], a[3], a[4], a[5])); };
    char* path0 = ptr<char>(a[0]);
    char* path1 = ptr<char>(a[1]);
    switch (r[28]) {
    case 17: return host(syscall(SYS_getcwd, path0, a[1]));
    case 24: return host(dup3((int)a[0], (int)a[1], (int)a[2]));
    case 25: return host(fcntl((int)a[0], (int)a[1], (int)a[2]));
    case 29: return host(syscall(SYS_ioctl, (int)a[0], a[1], ptr<void>(a[2])));
    case 33: return host(mknodat((int)a[0], path1, a[2], a[3]));
    case 34: return host(mkdirat((int)a[0], path1, a[2]));
    case 35: return host(unlinkat((int)a[0], path1, (int)a[2]));
    case 36: return host(symlinkat(path0, (int)a[1], ptr<char>(a[2])));
    case 37: return host(linkat((int)a[0], path1, (int)a[2], ptr<char>(a[3]), (int)a[4]));
    case 43: {  // statfs: words
      struct statfs s;
      if (statfs(path0, &s))
        return -errno;
      const uint32_t v[] = {(uint32_t)s.f_type, (uint32_t)s.f_bsize, (uint32_t)s.f_blocks, (uint32_t)s.f_bfree,
                            (uint32_t)s.f_bavail, (uint32_t)s.f_files, (uint32_t)s.f_ffree, 0, 0, (uint32_t)s.f_namelen,
                            (uint32_t)s.f_frsize, (uint32_t)s.f_flags, 0, 0, 0, 0};
      void* out = ptr<void>(a[1]);
      if (!out)
        return -EFAULT;
      memcpy(out, v, sizeof(v));
      return 0;
    }
    case 45: return host(truncate(path0, (int32_t)a[1]));
    case 46: return host(ftruncate((int)a[0], (int32_t)a[1]));
    case 49: return host(chdir(path0));
    case 53: return host(fchmodat((int)a[0], path1, a[2], 0));
    case 54: return host(fchownat((int)a[0], path1, a[2], a[3], (int)a[4]));
    case 56: return host(openat((int)a[0], path1 && std::string_view(path1) == "/proc/self/exe" ? path : path1, (int)a[2], a[3]));
    case 57: return host(close((int)a[0]));
    case 59: return host(pipe2(ptr<int>(a[0]), (int)a[1]));
    case 61: return raw(SYS_getdents64);
    case 62: return host(lseek((int)a[0], (int32_t)a[1], (int)a[2]));
    case 63: return raw(SYS_read);
    case 64: return raw(SYS_write);
    case 78: return host(readlinkat((int)a[0], path1, ptr<char>(a[2]), a[3]));
    case 81: sync(); return 0;
    case 82: return host(fsync((int)a[0]));
    case 88: {  // utimensat
      timespec ts[2];
      if (const Time32* t32 = ptr<Time32>(a[2]))
        ts[0] = t32[0].wide(), ts[1] = t32[1].wide();
      return host(syscall(SYS_utimensat, (int)a[0], path1, a[2] ? ts : nullptr, (int)a[3]));
    }
    case 93:  // exit, exit_group
    case 94: _exit((int)a[0] & 255);
    case 101: {  // nanosleep
      const Time32* req = ptr<Time32>(a[0]);
      if (!req)
        return -EFAULT;
      const timespec ts = req->wide();
      return host(nanosleep(&ts, nullptr));
    }
    case 113: {  // clock_gettime
      Time32* out = ptr<Time32>(a[1]);
      if (!out)
        return -EFAULT;
      timespec ts;
      if (clock_gettime((clockid_t)a[0], &ts))
        return -errno;
      *out = {(int32_t)ts.tv_sec, (int32_t)ts.tv_nsec};
      return 0;
    }
    case 129: return host(kill((pid_t)a[0], (int)a[1]));
    case 134: return 0;  // rt_sigaction
    case 160: return host(syscall(SYS_uname, path0));
    case 166: return umask(a[0]);
    case 172: return getpid();
    case 215:  // munmap
      if (a[0] & (PAGE - 1) || !a[1])
        return -EINVAL;
      return mmap(base + a[0], pages(a[1]), PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE | MAP_FIXED, -1, 0) == MAP_FAILED ? -errno : 0;
    case 220: return host(fork());  // clone
    case 221: {                     // execve: the pointers in 64 bits
      auto list = [&](uint32_t p) {
        std::vector<char*> v;
        for (const uint32_t* s = ptr<uint32_t>(p); s && *s; s++)
          v.push_back(ptr<char>(*s));
        v.push_back(nullptr);
        return v;
      };
      return host(execve(path0, list(a[1]).data(), list(a[2]).data()));
    }
    case 222: return mapMemory(a[0], a[1], (int)a[2], (int)a[3], (int)a[4], a[5]);
    case 226: return host(mprotect(base + a[0], pages(a[1]), (int)a[2] & ~PROT_EXEC));
    case 260: return host(wait4((pid_t)a[0], ptr<int>(a[1]), (int)a[2], nullptr));
    case 261: return host(syscall(SYS_prlimit64, a[0], a[1], ptr<void>(a[2]), ptr<void>(a[3])));
    case 276: return host(syscall(SYS_renameat2, (int)a[0], path1, (int)a[2], ptr<char>(a[3]), a[4]));
    case 291: return host(syscall(SYS_statx, (int)a[0], path1, a[2], a[3], ptr<void>(a[4])));
    default: return -ENOSYS;
    }
  }

  // --- the program and its stack ---
  bool load(const std::vector<uint8_t>& img) {
    Elf32_Ehdr eh;
    if (img.size() < sizeof(eh))
      return false;
    memcpy(&eh, img.data(), sizeof(eh));
    if (memcmp(eh.e_ident, ELFMAG, SELFMAG) || eh.e_ident[EI_CLASS] != ELFCLASS32 || eh.e_machine != EM_860 || eh.e_type != ET_EXEC)
      return false;
    for (uint32_t k = 0; k < eh.e_phnum; k++) {
      Elf32_Phdr ph;
      const uint64_t at = eh.e_phoff + (uint64_t)k * eh.e_phentsize;
      if (at + sizeof(ph) > img.size())
        return false;
      memcpy(&ph, &img[at], sizeof(ph));
      if (ph.p_type != PT_LOAD || !ph.p_memsz)
        continue;
      if ((uint64_t)ph.p_offset + ph.p_filesz > img.size() || (uint64_t)ph.p_vaddr + ph.p_memsz > SPACE)
        return false;
      const uint64_t lo = ph.p_vaddr & ~(PAGE - 1);
      if (mprotect(base + lo, pages((uint64_t)ph.p_vaddr + ph.p_memsz - lo), PROT_READ | PROT_WRITE))
        return false;
      memcpy(base + ph.p_vaddr, &img[ph.p_offset], ph.p_filesz);
    }
    pc = eh.e_entry;
    return true;
  }
  void initStack(int argc, char** argv) {
    uint32_t sp = STACK_TOP;
    std::vector<uint32_t> words = {(uint32_t)argc};
    for (char** list : {argv, environ}) {
      for (char** s = list; *s; s++) {
        const uint32_t n = (uint32_t)strlen(*s) + 1;
        sp -= n;
        memcpy(base + sp, *s, n);
        words.push_back(sp);
      }
      words.push_back(0);
    }
    words.push_back(0);  // AT_NULL
    words.push_back(0);
    sp = (sp - 4 * (uint32_t)words.size()) & ~15u;
    memcpy(base + sp, words.data(), 4 * words.size());
    r[2] = sp;
  }
};

int main(int argc, char** argv) {
  int k = 1;
  if (argc > 3 && std::string_view(argv[1]) == "-t") {
    alarm((unsigned)atoi(argv[2]));
    k = 3;
  }
  if (k >= argc) {
    fprintf(stderr, "usage: i860run [-t SECONDS] PROGRAM [ARGUMENT...]\n");
    return 2;
  }
  std::vector<uint8_t> img;
  FILE* fp = fopen(argv[k], "rb");
  if (!fp) {
    perror(argv[k]);
    return 2;
  }
  uint8_t buf[65536];
  for (size_t n; (n = fread(buf, 1, sizeof(buf), fp));)
    img.insert(img.end(), buf, buf + n);
  fclose(fp);

  static Cpu cpu;
  cpu.path = argv[k];
  void* p = mmap(nullptr, SPACE + PAGE, PROT_NONE, MAP_PRIVATE | MAP_ANONYMOUS | MAP_NORESERVE, -1, 0);
  if (p == MAP_FAILED) {
    perror("mmap");
    return 2;
  }
  cpu.base = (uint8_t*)p;
  if (mprotect(cpu.base + STACK_TOP - STACK_SIZE, STACK_SIZE, PROT_READ | PROT_WRITE) || !cpu.load(img)) {
    fprintf(stderr, "i860run: %s: no static i860 program\n", argv[k]);
    return 2;
  }
  cpu.initStack(argc - k, argv + k);
  cpu.run();
}
