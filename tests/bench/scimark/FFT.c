#include <stdio.h>
#include <stdlib.h>
#include <math.h>

#include "FFT.h"

#define PI  3.1415926535897932

/*-----------------------------------------------------------------------*/

static ptrdiff_t int_log2(ptrdiff_t n);

double FFT_num_flops(ptrdiff_t N)
{

     double Nd = (double) N;
     double logN = (double) int_log2(N);

     return (5.0*Nd-2)*logN + 2*(Nd+1);
}

static ptrdiff_t int_log2 (ptrdiff_t n)
{
    ptrdiff_t k = 1;
    ptrdiff_t log = 0;
    for(/*k=1*/; k < n; k *= 2, log++);
    if (n != (1 << log))
    {
      printf("FFT: Data length is not a power of 2!: %td ",n);
      exit(1);
    }
    return log; 
}

static void FFT_transform_internal (ptrdiff_t N, double *data, int direction) {
    ptrdiff_t n = N/2;
    ptrdiff_t bit = 0;
    ptrdiff_t logn;
    ptrdiff_t dual = 1;

    if (n == 1) return;         /* Identity operation! */
    logn = int_log2(n);


    if (N == 0) return;    

    /* bit reverse the input data for decimation in time algorithm */
    FFT_bitreverse(N, data) ;

    /* apply fft recursion */
    /* this loop executed int_log2(N) times */
    for (bit = 0; bit < logn; bit++, dual *= 2) {
      double w_real = 1.0;
      double w_imag = 0.0;
      ptrdiff_t a;
      ptrdiff_t b;

      double theta = 2.0 * direction * PI / (2.0 * (double) dual);
      double s = sin(theta);
      double t = sin(theta / 2.0);
      double s2 = 2.0 * t * t;

      for (a=0, b = 0; b < n; b += 2 * dual) {
        ptrdiff_t i = 2*b ;
        ptrdiff_t j = 2*(b + dual);

        double wd_real = data[j] ;
        double wd_imag = data[j+1] ;
          
        data[j]   = data[i]   - wd_real;
        data[j+1] = data[i+1] - wd_imag;
        data[i]  += wd_real;
        data[i+1]+= wd_imag;
      }
      
      /* a = 1 .. (dual-1) */
      for (a = 1; a < dual; a++) {
        /* trignometric recurrence for w-> exp(i theta) w */
        {
          double tmp_real = w_real - s * w_imag - s2 * w_real;
          double tmp_imag = w_imag + s * w_real - s2 * w_imag;
          w_real = tmp_real;
          w_imag = tmp_imag;
        }
        for (b = 0; b < n; b += 2 * dual) {
          ptrdiff_t i = 2*(b + a);
          ptrdiff_t j = 2*(b + a + dual);

          double z1_real = data[j];
          double z1_imag = data[j+1];
              
          double wd_real = w_real * z1_real - w_imag * z1_imag;
          double wd_imag = w_real * z1_imag + w_imag * z1_real;

          data[j]   = data[i]   - wd_real;
          data[j+1] = data[i+1] - wd_imag;
          data[i]  += wd_real;
          data[i+1]+= wd_imag;
        }
      }
    }
  }


void FFT_bitreverse(ptrdiff_t N, double *data) {
    /* This is the Goldrader bit-reversal algorithm */
    ptrdiff_t n=N/2;
    ptrdiff_t nm1 = n-1;
    ptrdiff_t i=0; 
    ptrdiff_t j=0;
    for (; i < nm1; i++) {

      /*ptrdiff_t ii = 2*i; */
      ptrdiff_t ii = i << 1;

      /*ptrdiff_t jj = 2*j; */
      ptrdiff_t jj = j << 1;

      /* ptrdiff_t k = n / 2 ; */
      ptrdiff_t k = n >> 1;

      if (i < j) {
        double tmp_real    = data[ii];
        double tmp_imag    = data[ii+1];
        data[ii]   = data[jj];
        data[ii+1] = data[jj+1];
        data[jj]   = tmp_real;
        data[jj+1] = tmp_imag; }

      while (k <= j) 
      {
        /*j = j - k ; */
        j -= k;

        /*k = k / 2 ;  */
        k >>= 1 ; 
      }
      j += k ;
    }
  }


void FFT_transform(ptrdiff_t N, double *data)
{
    FFT_transform_internal(N, data, -1);
}


void FFT_inverse(ptrdiff_t N, double *data)
{
    ptrdiff_t n = N/2;
    double norm = 0.0;
    ptrdiff_t i=0;
    FFT_transform_internal(N, data, +1);

    /* Normalize */


    norm=1/((double) n);
    for(i=0; i<N; i++)
      data[i] *= norm;
  
}


