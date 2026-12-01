#include <stddef.h>

void FFT_transform(ptrdiff_t N, double *data);
void FFT_inverse(ptrdiff_t N, double *data);
void FFT_bitreverse(ptrdiff_t N, double *data);
double FFT_num_flops(ptrdiff_t N);
