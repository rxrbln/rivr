// loads unwind.cc's library twice, exceptions of its own between
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char** argv) {
  for (int k = 0; k < 2; k++) {
    void* h = argc > 1 ? dlopen(argv[1], RTLD_NOW) : nullptr;
    void (*run)() = h ? (void (*)())dlsym(h, "run") : nullptr;
    if (!run)
      return puts(dlerror());
    if (k)
      run();
    dlclose(h);
    try {
      throw k;
    } catch (int) {
    }
  }
}
