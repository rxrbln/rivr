// not-on: x86-64 x32 arm64 i386 i386-windows i386-krnl x86-64-windows ppc m68k
// error: definitions of functions with '...' are not supported yet
int sum(int n, ...) { return n; }
