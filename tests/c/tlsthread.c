// Thread-local variables of several threads with the C library: each thread's
// own values, addresses and alignment, also in the JIT, before and after others end
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <pthread.h>
#include <stdint.h>
#include <stdio.h>

enum { THREADS = 8,
       ROUNDS = 50 };

static int shared = 3;
_Thread_local int* ptr = &shared;
static _Thread_local char text[5] = "abcd";
static _Thread_local long sums[1000];
static _Thread_local char line[3] __attribute__((aligned(64))) = {1, 2, 3};
_Thread_local double d = 1.5;
static int* seen[THREADS];
static _Thread_local int id;

// macOS has no pthread_barrier_t
static pthread_mutex_t lock = PTHREAD_MUTEX_INITIALIZER;
static pthread_cond_t full = PTHREAD_COND_INITIALIZER;
static int waiting, round;
static void meet(void) {
  pthread_mutex_lock(&lock);
  int r = round;
  if (++waiting == THREADS) {
    waiting = 0, round++;
    pthread_cond_broadcast(&full);
  }
  while (r == round)
    pthread_cond_wait(&full, &lock);
  pthread_mutex_unlock(&lock);
}

__attribute__((noinline)) static void add(long n) {
  for (int k = 0; k < 1000; k++)
    sums[k] += n + k;
}
__attribute__((noinline)) static int* where(int leave) {
  if (leave)
    return 0;
  return &id;
}

static void* run(void* arg) {
  int me = (int)(intptr_t)arg, bad = 0;
  bad += id != 0 || ptr != &shared || text[3] != 'd' || text[4] || d != 1.5 || line[2] != 3;
  for (int k = 0; k < 1000; k++)
    bad += sums[k] != 0;
  bad += ((uintptr_t)line & 63) != 0;
  id = me;
  text[0] = 'A' + me;
  seen[me] = where(0);
  meet();
  for (int k = 0; k < THREADS; k++)
    bad += *seen[k] != k || (k != me && seen[k] == &id);
  meet();
  for (int k = 0; k < 100; k++)
    add(me);
  bad += sums[999] != 100l * (me + 999) || text[0] != 'A' + me || id != me;
  return (void*)(intptr_t)bad;
}

__attribute__((destructor)) static void last(void) { printf("exit %d %s\n", id, text); }

int main() {
  int bad = 0;
  id = 42;
  for (int r = 0; r < ROUNDS; r++) {
    pthread_t t[THREADS];
    void* res;
    for (int k = 0; k < THREADS; k++)
      pthread_create(&t[k], 0, run, (void*)(intptr_t)k);
    for (int k = 0; k < THREADS; k++) {
      pthread_join(t[k], &res);
      bad += (int)(intptr_t)res;
    }
  }
  add(7);
  printf("%d %d %s %ld %g\n", bad, id, text, sums[3], d);
  return 0;
}
