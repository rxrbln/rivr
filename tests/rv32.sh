#!/bin/sh
# rivr - RV32's own instructions and object flags, read by llvm-objdump and llvm-readelf
# Copyright (C) 2026 René Rebe <rene@exactco.de>
# SPDX-License-Identifier: GPL-2.0-only
set -eu
cd "$(dirname "$0")/.."
ulimit -d "${RIVR_MEMLIMIT:-2097152}"
command -v llvm-objdump > /dev/null && command -v llvm-readelf > /dev/null || { echo "rv32: skipped, no llvm-objdump"; exit 0; }
mkdir -p tmp
d=$(mktemp -d tmp/rv32.XXXXXX)
trap 'rm -rf "$d"' EXIT

cat > "$d/t.c" <<'C'
typedef unsigned u32;
typedef unsigned long long u64;
typedef union { double d; u64 u; } Bits;
u32 swap(u32 x) { return __builtin_bswap32(x); }
u32 half(u32 x) { return (unsigned short)x; }
u32 rot(u32 x) { return x << 7 | x >> 25; }
u32 sh2(u32 x, u32 y) { return x * 4 + y; }
u32 bset(u32 x, u32 n) { return x | 1u << n; }
u32 clz(u32 x) { return __builtin_clz(x); }
int sel(int c, int x) { return c ? x : 0; }
int sum(int a, int b) { return a + b; }
u64 sum64(u64 a, u64 b) { return a + b; }
u64 wide(u32 a, u32 b) { return (u64)a * b; }
float ldf(float* p) { return p[3]; }
void stf(float* p, float v) { p[3] = v; }
double cvt(int x) { return x; }
u64 bits(double x) { Bits v = {x}; return v.u; }
double from_bits(u64 u) { Bits v; v.u = u; return v.d; }
double one(void) { return 1; }
u32 pk32(u32 a, u32 b) { return (a & 0xffffu) | (b << 16); }
u32 pkh(u32 a, u32 b) { return (a & 0xffu) | ((b & 0xffu) << 8); }
u32 sel_or(int c, u32 x, u32 m) { return c ? (x | m) : x; }
#ifdef __GCC_HAVE_SYNC_COMPARE_AND_SWAP_4
int add1(int* p) { return __atomic_fetch_add(p, 1, __ATOMIC_SEQ_CST); }
unsigned char addb(unsigned char* p, unsigned char v) { return __atomic_fetch_add(p, v, __ATOMIC_SEQ_CST); }
unsigned short xchgh(unsigned short* p, unsigned short v) { return __atomic_exchange_n(p, v, __ATOMIC_SEQ_CST); }
int cas32(int* p, int e, int d) { return __sync_val_compare_and_swap(p, e, d); }
unsigned char cas8(unsigned char* p, unsigned char e, unsigned char d) { return __sync_val_compare_and_swap(p, e, d); }
unsigned short cas16(unsigned short* p, unsigned short e, unsigned short d) { return __sync_val_compare_and_swap(p, e, d); }
#endif
C

fails=0
fail() { echo "FAIL rv32 $*"; fails=1; }
# CPU-OPTIONS FLAGS ARCH: the object, its ELF flags (float ABI | RVC), its
# architecture attribute and its code, decoded for that
object() {
	opts=$1
	timeout "${RIVR_TIMEOUT:-300}" "${RIVR:-build/rivr}" -O2 -c --target rv32 $1 "$d/t.c" -o "$d/o"
	llvm-readelf -h "$d/o" > "$d/h"
	grep -q "Class: *ELF32" "$d/h" && grep -q "Machine: *RISC-V" "$d/h" && grep -qE "Flags: *$2(,|$)" "$d/h" ||
		fail "$1: $(grep Flags "$d/h")"
	llvm-readelf -A "$d/o" | grep -q "Value: $3\$" || fail "$1: $(llvm-readelf -A "$d/o" | grep rv32)"
	llvm-objdump -d --no-show-raw-insn -M no-aliases "$d/o" > "$d/s"
	# (without C the zeros between functions are none)
	case $3 in *_c2p0*) ! grep "<unknown>" "$d/s" || fail "$1: undecoded instructions" ;; esac
}
# FUNCTION "NAME ...": its instructions up to the return
code() {
	got=$(awk -v f="<$1>:" '/^[0-9a-f]+ </ { on = $2 == f; next } on && NF { print $2; if ($2 ~ /jr|jal/) exit }' "$d/s" | tr '\n' ' ')
	[ "$got" = "$2 " ] || fail "$opts $1: $got"
}

object "" "0x5" rv32i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zicsr2p0
code sum "c.add c.jr"
code sum64 "c.add sltu add add c.jr"
code rot "srli slli or c.jr"
code wide "mulhu mul c.mv c.jr"
code ldf "c.flw c.jr"
code stf "c.fsw c.jr"
code cvt "fcvt.d.w c.jr"
code bits "c.addi16sp c.fsdsp c.lwsp c.lwsp c.addi16sp c.jr"
code add1 "c.li amoadd.w.aqrl c.jr"
object "--cpu +zba+zbb+zbs+zicond+zfa" "0x5" rv32i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zicond1p0_zicsr2p0_zfa1p0_zba1p0_zbb1p0_zbs1p0
code swap "rev8 c.jr"
code half "zext.h c.jr"
code rot "rori c.jr"
code sh2 "sh2add c.jr"
code bset "bset c.jr"
code clz "clz c.jr"
code sel "czero.eqz c.jr"
code sel_or "czero.eqz or c.jr"
code bits "fmv.x.w fmvh.x.d c.jr"
code from_bits "fmvp.d.x c.jr"
code one "fli.d c.jr"
object "--cpu +zbkb" "0x5" rv32i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zicsr2p0_zbkb1p0
code swap "rev8 c.jr"
code half "zext.h c.jr"
code pk32 "pack c.jr"
code pkh "packh c.jr"
object "--cpu +zbb+zcb" "0x5" rv32i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zicsr2p0_zca1p0_zcb1p0_zbb1p0
code half "c.zext.h c.jr"
object "--cpu +zacas+zabha" "0x5" rv32i2p1_m2p0_a2p1_f2p2_d2p2_c2p0_zicsr2p0_zabha1p0_zacas1p0
code cas32 "amocas.w.aqrl c.mv c.jr"
code cas8 "amocas.b.aqrl andi c.jr"
code cas16 "amocas.h.aqrl slli srli c.jr"
code addb "amoadd.b.aqrl andi c.jr"
code xchgh "amoswap.h.aqrl slli srli c.jr"
object "--cpu +zbb+zcb-c" "0x5" rv32i2p1_m2p0_a2p1_f2p2_d2p2_zicsr2p0_zca1p0_zcb1p0_zbb1p0
code half "c.zext.h c.jr"
code sum "c.add c.jr"
code ldf "flw c.jr"
code stf "fsw c.jr"
object "--cpu -c" "0x4" rv32i2p1_m2p0_a2p1_f2p2_d2p2_zicsr2p0
code sum "add jalr"
object "--cpu -d" "0x3" rv32i2p1_m2p0_a2p1_f2p2_c2p0_zicsr2p0
code ldf "c.flw c.jr"
object "--cpu -d-f" "0x1" rv32i2p1_m2p0_a2p1_c2p0
code ldf "c.lw c.jr"
grep -qE "[[:space:]](c\.)?f(lw|ld|sw|sd|cvt|add|mul|mv|sgnj)" "$d/s" && fail "float instructions in rv32imac"
object "--cpu -a" "0x5" rv32i2p1_m2p0_f2p2_d2p2_c2p0_zicsr2p0
grep -qE "[[:space:]](amo|lr\.|sc\.)" "$d/s" && fail "atomic instructions without A"
object "--cpu -m" "0x5" rv32i2p1_a2p1_f2p2_d2p2_c2p0_zicsr2p0
grep -qE "[[:space:]](mul|div|rem)" "$d/s" && fail "multiplications without M"
object "--cpu -m-a-f-d-c" "0x0" rv32i2p1
[ $fails = 0 ] && echo "rv32 passed"
exit $fails
