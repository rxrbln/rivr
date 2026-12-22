// not-on: x86-64 arm64 i386 i386-windows i386-krnl
// error: definitions of functions with '...' are not supported yet
int sum(int n, ...) { return n; }
