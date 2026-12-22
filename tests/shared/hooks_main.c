/* loads and closes hooks.cc's library */
#include <dlfcn.h>
#include <stdio.h>

int main(int argc, char** argv) {
  void* h = argc > 1 ? dlopen(argv[1], RTLD_NOW) : 0;
  puts(h ? "open" : dlerror());
  if (h)
    dlclose(h);
  puts("closed");
  return 0;
}
