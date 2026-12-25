// only: x86-64 x32 arm64 i386 ppc m68k rv64 rv32 ppc64 ppc64be arm mips mipsel mips64 mips64el sparc sparc64 sh4 alpha ia64 hppa hppa64 i860 bfin x86-64-windows i386-windows i386-dos ppc-macos m68k-amigaos
// with: tests/c/variadic_def.c
/* functions with '...' called in one file and defined in a later one */
#include "rt.h"

int vsum(int n, ...);
double vmean(int n, ...);
int vsum_first(int n);

int main(void) {
  int (*f)(int, ...) = vsum;
  puti(vsum(3, 10, 20, 12));
  puti(f(2, 1, 2));
  puti((int)(vmean(4, 1.0, 2.0, 3.0, 4.0) * 10));
  puti(vsum_first(8));
  putstr("\n");
  return 0;
}
