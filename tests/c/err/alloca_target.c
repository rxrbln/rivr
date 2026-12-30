// error: alloca is not supported on this target yet
// not-on: x86-64 x32 i386 arm64 rv64 rv32 ppc ppc64 ppc64be x86-64-windows i386-windows i386-dos ppc-macos bfin
void g(void* p) {}
int main(void) {
  g(__builtin_alloca(16));
  return 0;
}
