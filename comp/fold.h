// rivr - constant evaluation shared by lowering and the optimizer
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#pragma once
#include "ir.h"

// IT_W constants are kept sign extended from the word size
inline i64 canonW(i64 v, u32 wordBits) { return wordBits == 32 ? (i64)(i32)(u32)v : v; }
i64 extConst(i64 v, u32 bits, bool sign);
// RotL or RotR of the low w bits of a, zero extended
i64 foldRot(Op op, i64 a, i64 n, u32 w);

// binary operation on constants of operand type ty; compares yield 0 or 1.
// false when the result is not a constant (division by zero)
// cmpBits 32: a compare of the low 32 bits (imm 32 of Eq ... LeU)
bool foldBinary(Op op, u8 ty, i64 a, i64 b, u32 wordBits, i64& r, u32 cmpBits = 0);

// unary operation and conversion; ty is the result, srcTy the operand type.
// float to integer conversions only fold when the value is in range
bool foldUnary(Op op, u8 ty, u8 srcTy, i64 a, i64 imm, bool sign, u32 wordBits, i64& r);

double decodeFloat(u8 ty, i64 bits);
i64 encodeFloat(u8 ty, double v);
