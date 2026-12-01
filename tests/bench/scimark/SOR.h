#include <stddef.h>

double SOR_num_flops(ptrdiff_t M, ptrdiff_t N, ptrdiff_t num_iterations);
void SOR_execute(ptrdiff_t M, ptrdiff_t N,double omega, double **G, ptrdiff_t num_iterations);

