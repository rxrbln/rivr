// rivr - the external names of SciMark 2.0's C kernels (tests/bench/scimark,
// NIST, public domain; sizes, counts and indices retyped ptrdiff_t as
// rivr's isize) prefixed by PFX: included before each of its files, one
// archive per set of compiler flags for tests/bench/scimark.c
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)
#define K(name) CAT(PFX, name)
#define FFT_num_flops K(FFT_num_flops)
#define FFT_transform K(FFT_transform)
#define FFT_inverse K(FFT_inverse)
#define FFT_bitreverse K(FFT_bitreverse)
#define SOR_num_flops K(SOR_num_flops)
#define SOR_execute K(SOR_execute)
#define MonteCarlo_num_flops K(MonteCarlo_num_flops)
#define MonteCarlo_integrate K(MonteCarlo_integrate)
#define SparseCompRow_num_flops K(SparseCompRow_num_flops)
#define SparseCompRow_matmult K(SparseCompRow_matmult)
#define LU_num_flops K(LU_num_flops)
#define LU_copy_matrix K(LU_copy_matrix)
#define LU_factor K(LU_factor)
#define new_Random_seed K(new_Random_seed)
#define new_Random K(new_Random)
#define Random_delete K(Random_delete)
#define Random_nextDouble K(Random_nextDouble)
#define RandomVector K(RandomVector)
#define RandomMatrix K(RandomMatrix)
#define new_Array2D_double K(new_Array2D_double)
#define Array2D_double_delete K(Array2D_double_delete)
#define Array2D_double_copy K(Array2D_double_copy)
