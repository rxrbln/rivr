#include <stddef.h>

#ifndef ARRAY_H
#define ARRAY_H

double **new_Array2D_double(ptrdiff_t M, ptrdiff_t N);
void Array2D_double_delete(ptrdiff_t M, ptrdiff_t N, double **A);
void Array2D_double_copy(ptrdiff_t M, ptrdiff_t N, double **B, double **A);

#endif
