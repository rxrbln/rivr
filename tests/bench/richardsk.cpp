// rivr - Martin Richards' benchmark (1980; the C version by M. J. Jordan,
// Cambridge Computer Laboratory, made ANSI C by M. Richards 1996, which
// invites re-implementations in any language) in C++ with the structure
// of tests/lib/richards.rv: a task class per kind with a virtual run(pkt),
// its registers as fields; the scheduler, queues and counts as in the C
// version. PFX_richards(n, out) for tests/bench/richards.c, one object per
// set of compiler flags (-fno-exceptions -fno-rtti: no C++ runtime).
// Copyright (C) 2026 René Rebe <rene@exactco.de>
// SPDX-License-Identifier: GPL-2.0-only
#include <stdint.h>

#define CAT2(a, b) a##b
#define CAT(a, b) CAT2(a, b)

namespace {

const int32_t BUFSIZE = 3;
const int32_t I_IDLE = 1, I_WORK = 2, I_HANDLERA = 3, I_HANDLERB = 4, I_DEVA = 5, I_DEVB = 6;
const int32_t PKTBIT = 1, WAITBIT = 2, HOLDBIT = 4, NOTHOLDBIT = 0xfffb;
const int32_t S_RUN = 0, S_RUNPKT = 1, S_WAIT = 2, S_WAITPKT = 3, S_HOLDWAITPKT = 7;
const int32_t K_DEV = 1000, K_WORK = 1001;
const int64_t MAXINT = 32767;

struct Packet {
  Packet* link;
  int32_t id;
  int32_t kind;
  int32_t a1;
  uint8_t a2[4];
};

const char* const alphabet = "0ABCDEFGHIJKLMNOPQRSTUVWXYZ";
struct Task;
Task* tasktab[11];
Task* tasklist = nullptr;
Task* tcb = nullptr;
int32_t taskid = 0;
int64_t qpktcount = 0;
int64_t holdcount = 0;

struct Task {
  Task* link;
  int32_t id;
  int32_t pri;
  Packet* wkq;
  int32_t state;
  Task(int32_t i, int32_t p, Packet* q, int32_t s) : link(tasklist), id(i), pri(p), wkq(q), state(s) {
    tasktab[i] = this;
    tasklist = this;
  }
  virtual Task* run(Packet* pkt) { return nullptr; }
};

void append(Packet* pkt, Packet** head) {
  pkt->link = nullptr;
  if (!*head) { *head = pkt; return; }
  Packet* p = *head;
  while (p->link) p = p->link;
  p->link = pkt;
}

Task* waitSelf() {
  tcb->state |= WAITBIT;
  return tcb;
}

Task* holdSelf() {
  holdcount += 1;
  tcb->state |= HOLDBIT;
  return tcb->link;
}

Task* findTask(int32_t id) { return id >= 1 && id <= 10 ? tasktab[id] : nullptr; }

Task* release(int32_t id) {
  Task* t = findTask(id);
  if (!t) return nullptr;
  t->state &= NOTHOLDBIT;
  return t->pri > tcb->pri ? t : tcb;
}

Task* qpkt(Packet* pkt) {
  Task* t = findTask(pkt->id);
  if (!t) return nullptr;
  qpktcount += 1;
  pkt->link = nullptr;
  pkt->id = taskid;
  if (!t->wkq) {
    t->wkq = pkt;
    t->state |= PKTBIT;
    if (t->pri > tcb->pri) return t;
  } else {
    append(pkt, &t->wkq);
  }
  return tcb;
}

struct IdleTask : Task {
  int64_t seed, count;
  IdleTask(int64_t n) : Task(I_IDLE, 0, nullptr, S_RUN), seed(1), count(n) {}
  Task* run(Packet* pkt) override {
    count -= 1;
    if (count == 0) return holdSelf();
    if ((seed & 1) == 0) {
      seed = (seed >> 1) & MAXINT;
      return release(I_DEVA);
    }
    seed = ((seed >> 1) & MAXINT) ^ 0xd008;
    return release(I_DEVB);
  }
};

struct WorkTask : Task {
  int32_t dest;
  int64_t chr;
  WorkTask(Packet* q) : Task(I_WORK, 1000, q, S_WAITPKT), dest(I_HANDLERA), chr(0) {}
  Task* run(Packet* pkt) override {
    if (!pkt) return waitSelf();
    dest = I_HANDLERA + I_HANDLERB - dest;
    pkt->id = dest;
    pkt->a1 = 0;
    for (int32_t i = 0; i <= BUFSIZE; i++) {
      chr += 1;
      if (chr > 26) chr = 1;
      pkt->a2[i] = alphabet[chr];
    }
    return qpkt(pkt);
  }
};

struct HandlerTask : Task {
  Packet* workq = nullptr;
  Packet* devq = nullptr;
  HandlerTask(int32_t id, int32_t pri, Packet* q) : Task(id, pri, q, S_WAITPKT) {}
  Task* run(Packet* pkt) override {
    if (pkt) {
      if (pkt->kind == K_WORK) append(pkt, &workq);
      else append(pkt, &devq);
    }
    if (workq) {
      Packet* w = workq;
      int32_t count = w->a1;
      if (count > BUFSIZE) {
        workq = w->link;
        return qpkt(w);
      }
      if (devq) {
        Packet* d = devq;
        devq = d->link;
        d->a1 = w->a2[count];
        w->a1 = count + 1;
        return qpkt(d);
      }
    }
    return waitSelf();
  }
};

struct DevTask : Task {
  Packet* pending = nullptr;
  DevTask(int32_t id, int32_t pri) : Task(id, pri, nullptr, S_WAIT) {}
  Task* run(Packet* pkt) override {
    if (!pkt) {
      if (!pending) return waitSelf();
      Packet* p = pending;
      pending = nullptr;
      return qpkt(p);
    }
    pending = pkt;
    return holdSelf();
  }
};

void schedule() {
  while (tcb) {
    Packet* pkt = nullptr;
    int32_t st = tcb->state;
    if (st == S_WAITPKT) {
      pkt = tcb->wkq;
      tcb->wkq = pkt->link;
      tcb->state = tcb->wkq ? S_RUNPKT : S_RUN;
    }
    if (st == S_WAITPKT || st == S_RUN || st == S_RUNPKT) {
      taskid = tcb->id;
      tcb = tcb->run(pkt);
    } else if (st >= S_WAIT && st <= S_HOLDWAITPKT) {
      tcb = tcb->link;
    } else {
      return;
    }
  }
}

Packet* mkpkt(Packet* p, Packet* link, int32_t id, int32_t kind) {
  p->link = link;
  p->id = id;
  p->kind = kind;
  p->a1 = 0;
  for (int32_t i = 0; i <= BUFSIZE; i++) p->a2[i] = 0;
  return p;
}

} // namespace

extern "C" void CAT(PFX, richards)(int64_t n, int64_t* out) {
  for (int32_t i = 0; i < 11; i++) tasktab[i] = nullptr;
  tasklist = nullptr;
  qpktcount = 0;
  holdcount = 0;
  Packet pk[8] = {};
  IdleTask idle(n);
  Packet* q = mkpkt(&pk[0], nullptr, 0, K_WORK);
  q = mkpkt(&pk[1], q, 0, K_WORK);
  WorkTask work(q);
  q = mkpkt(&pk[2], nullptr, I_DEVA, K_DEV);
  q = mkpkt(&pk[3], q, I_DEVA, K_DEV);
  q = mkpkt(&pk[4], q, I_DEVA, K_DEV);
  HandlerTask ha(I_HANDLERA, 2000, q);
  q = mkpkt(&pk[5], nullptr, I_DEVB, K_DEV);
  q = mkpkt(&pk[6], q, I_DEVB, K_DEV);
  q = mkpkt(&pk[7], q, I_DEVB, K_DEV);
  HandlerTask hb(I_HANDLERB, 3000, q);
  DevTask da(I_DEVA, 4000);
  DevTask db(I_DEVB, 5000);
  tcb = tasklist;
  schedule();
  out[0] = qpktcount;
  out[1] = holdcount;
}
