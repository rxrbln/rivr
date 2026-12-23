// not-on: x86-64 x86-64-krnl x32 arm arm-krnl arm64-macos hppa mips mipsel sh4 bpf bpfeb bpfel
// error: long double is not supported yet
long double f(void);
int main(void) { return f() > 1; }
