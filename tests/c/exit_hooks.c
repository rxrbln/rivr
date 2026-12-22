// exit: 3
/* the destructor attribute's functions run once, last first, also from the program's exit(),
   which one of them may call */
#include "rt.h"

void exit(long long);

__attribute__((destructor)) static void first(void) {
  putstr("last\n");
  exit(3);
}
__attribute__((destructor)) static void second(void) { putstr("destructors\n"); }

static void leave(int c) {
  if (c)
    exit(c);
}

int main(void) {
  putstr("main\n");
  leave(4);
  putstr("not here\n");
  return 0;
}
