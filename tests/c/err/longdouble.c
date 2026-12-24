// not-on: x86-64 x86-64-krnl x32 arm arm-krnl arm64-macos hppa mips mipsel sh4 bpf bpfeb bpfel x86-64-windows i386-windows i386-dos x86-64-macos i386 m68k m68k-amigaos rv64 arm64 alpha mips64 mips64el sparc sparc64 ppc ppc64 ppc64be ppc-macos
// error: long double is not supported yet
long double f(void);
int main(void) { return f() > 1; }
