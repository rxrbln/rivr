#include <stddef.h>
#ifndef LU_H
#define LU_H

double LU_num_flops(ptrdiff_t N);
void LU_copy_matrix(ptrdiff_t M, ptrdiff_t N, double **lu, double **A);
int LU_factor(ptrdiff_t M, ptrdiff_t N, double **A, int *pivot);


#endif
