// rivr - constant evaluation shared by lowering and the optimizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

i64 extConst(i64 v, u32 bits, bool sign);
// IT_W constants are kept sign extended from the word size, IT_I32 ones from 32 bits
inline i64 canonW(i64 v, u32 wordBits) { return wordBits >= 64 ? v : extConst(v, wordBits, true); }
inline u32 intBits(u8 ty, u32 wordBits) { return ty == IT_I32 ? 32 : ty == IT_I64 ? 64
                                                                                  : wordBits; }
inline i64 canonTy(i64 v, u8 ty, u32 wordBits) { return canonW(v, intBits(ty, wordBits)); }
// RotL or RotR of the low w bits of a, zero extended, as a constant of type ty
i64 foldRot(Op op, u8 ty, i64 a, i64 n, u32 w, u32 wordBits);
// a signed Add, Sub, Mul, DivS or RemS of bits bits whose result does not fit
bool foldOverflows(Op op, i64 a, i64 b, u32 bits);
// CRC-32 step of crc with bytes low bytes of val (LSB first); castagnoli: 0x82f63b78 vs IEEE 0xedb88320
u32 foldCrc32(u32 crc, u64 val, u32 bytes, bool castagnoli);
u32 crc32Table(IRModule& M, bool castagnoli);

// binary operation on constants of operand type ty; compares yield 0 or 1.
// false when the result is not a constant (division by zero)
// cmpBits 32: a compare of the low 32 bits (imm 32 of Eq ... LeU)
bool foldBinary(Op op, u8 ty, i64 a, i64 b, u32 wordBits, i64& r, u32 cmpBits = 0);

// unary operation and conversion; ty is the result, srcTy the operand type.
// float to integer conversions only fold when the value is in range
bool foldUnary(Op op, u8 ty, u8 srcTy, i64 a, i64 imm, bool sign, u32 wordBits, i64& r);

double decodeFloat(u8 ty, i64 bits);
i64 encodeFloat(u8 ty, double v);
