// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
// local statics that several threads reach at once are made by one, after an exception by another
#include <pthread.h>
#include <stdio.h>
#include <unistd.h>

static int made, tries, destroyed;
static pthread_barrier_t start;

struct Slow {
  int v;
  Slow(int n) {
    usleep(20000);
    made++;
    v = n;
  }
  ~Slow() { destroyed++; }
};
struct Last {
  ~Last() { printf("%d destroyed\n", destroyed); }
} last;

static int number(int k) {
  usleep(5000);
  made++;
  return k;
}
inline Slow& shared() {
  static Slow s(5);
  return s;
}
template <int N>
int each() {
  static Slow s(N);
  static const int k = number(N);
  return s.v + k;
}

static void* run(void*) {
  pthread_barrier_wait(&start);
  long sum = shared().v;
  static Slow list[2] = {1, 2};
  sum += list[0].v + list[1].v + each<10>() + each<20>();
#ifdef THROWS
  for (;;)
    try {
      static int third = ++tries < 3 ? throw tries : number(100);
      sum += third;
      break;
    } catch (int) {
    }
#else
  tries = 3, sum += 100;
  static int hundred = number(100);
  (void)hundred;
#endif
  return (void*)sum;
}

int main() {
  pthread_t t[8];
  pthread_barrier_init(&start, 0, 8);
  for (pthread_t& x : t)
    pthread_create(&x, 0, run, 0);
  long sum = 0;
  for (pthread_t& x : t) {
    void* r;
    pthread_join(x, &r);
    sum += (long)r;
  }
  printf("%ld %d %d\n", sum, made, tries);
  return 0;
}
