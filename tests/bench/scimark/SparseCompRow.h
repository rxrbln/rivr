#include <stddef.h>

#ifndef SPARSE_COMPROW_H
#define SPARSE_COMPROW_H

double SparseCompRow_num_flops(ptrdiff_t N, ptrdiff_t nz, ptrdiff_t num_iterations);

void SparseCompRow_matmult( ptrdiff_t M, double *y, double *val, int *row,
        int *col, double *x, ptrdiff_t NUM_ITERATIONS);

#endif
