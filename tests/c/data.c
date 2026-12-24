// modes: obj jit
/* structs, unions, arrays, initializers, bit-fields, static storage */
#include "rt.h"
#include <stddef.h>
#include <stdint.h>

struct Point {
  int x, y;
};
typedef struct Node Node;
struct Node {
  Node* next;
  short v;
  struct Point at[2];
  union {
    int i;
    float f;
    unsigned char b[4];
  };
};
enum Color { RED, GREEN = 5, BLUE, NEG = -3 };

static int table[] = {1, 2, [5] = 6, 7};
static const char* const names[] = {"red", "green", [4] = "last"};
static struct Point pts[3] = {{1, 2}, {.y = 4}, 5, 6};
static const struct Point* where = &pts[1];
static int *mid = table + 3, *one = &pts[2].y;
static char text[8] = "abc", exact[3] = "xyz", open[] = "four";
static int matrix[2][3] = {{1, 2, 3}, {4, 5}};
static int flat[2][3] = {1, 2, 3, 4};
double half = 1.0 / 2, big = 3;
long long ll = -5;
unsigned char small = 300 - 45;
static int count(void) {
  static int n = 40;
  static int hits[3];
  hits[n % 3]++;
  return n++ + hits[1];
}
static int (*ops[])(void) = {count, &count};

struct Bits {
  unsigned a : 3;
  int b : 5;
  unsigned c : 12, : 0, d : 7;
  unsigned long long e : 40;
  _Bool f : 1;
  unsigned short g;
};
static struct Bits sb = {5, -3, 4000, 100, 0x123456789aull, 1, 77};

static struct Point add(struct Point a, struct Point b) {
  a.x += b.x;
  a.y += b.y;
  return a;
}
struct Big {
  long long v[5];
};
static struct Big fill(int n) {
  struct Big b = {{n, n + 1}};
  b.v[4] = n * n;
  return b;
}
static int sum(const struct Point* p, int n) {
  int s = 0;
  while (n--)
    s += p->x * p[0].y, p++;
  return s;
}
extern int later;
int later = 9;
int tentative;
int tentative;

static int range_calls;
static int next_val(void) { return 10 + ++range_calls; }
// AmigaOS loads programs at multiples of 8
#ifdef __AMIGA__
#define ALIGN_MASK 7
#else
#define ALIGN_MASK 63
#endif
_Alignas(64) char align64_bss[64];
_Alignas(64) int align64_data[4] = {1, 2, 3, 4};
_Alignas(64) const char align64_ro[64] = "ok";

int main(void) {
  for (int i = 0; i < (int)(sizeof table / sizeof *table); i++)
    I(table[i]);
  putstr(names[1]); putstr(names[4]); I(names[3] == 0); NL;
  I(pts[0].y); I(pts[1].x); I(pts[1].y); I(pts[2].x); I(where->y); I(*mid); I(*one); I(sizeof pts); NL;
  putstr(text); I(sizeof text); I(sizeof exact); I(exact[2]); I(sizeof open); I(matrix[1][1]); I(matrix[1][2]); I(flat[1][0]); NL;
  putd(half); putd(big); I(ll); I(small); I(ops[0]()); I(ops[1]()); I(count()); I(later + tentative); NL;

  struct Bits b = {0};
  b.a = 9; b.b = 17; b.c = 0xfff; b.d--; b.e = -1; b.f = 2; b.g = 1;
  I(b.a); I(b.b); I(b.c); I(b.d); U(b.e); I(b.f); I(b.g); I(b.b++); I(b.b); I(b.a += 15); I(b.a = 12); NL;
  I(sb.a); I(sb.b); I(sb.c); I(sb.d); U(sb.e); I(sb.f); I(sb.g); I(sizeof(struct Bits)); NL;

  Node n = {.v = 3, .at[1].y = 8, .at[0] = {1, 2}, .f = 1.0f}, m;
  m = n;
  m.next = &n;
  m.next->v++;
  I(m.v); I(n.v); I(m.at[0].x); I(m.next->at[1].y); I(m.i); I(m.i == (n.b[0] | n.b[1] << 8 | n.b[2] << 16 | n.b[3] << 24) || n.b[0] == 0x3f); NL;
  struct Point p = add(pts[0], (struct Point){10, 20}), *q = &(struct Point){7};
  I(p.x); I(p.y); I(add(p, p).y); I(q->x); I(q->y); I(sum(pts, 3)); I(fill(6).v[1]);
  struct Big g = fill(9);
  I(g.v[0] + g.v[4] + g.v[3]); NL;
  I(offsetof(struct Node, at[1].y) - offsetof(struct Node, at)); I(RED); I(BLUE); I(NEG); I(sizeof(enum Color));
  int* ap = (int[]){3, 4, 5};
  I(ap[2]); I(&matrix[1] - &matrix[0]); I(&matrix[1][2] - matrix[0]); I((char*)&p.y - (char*)&p); NL;
  int ra[4] = {[0 ... 3] = next_val()};
  int rb[4] = {[0 ... 3] = next_val(), [0] = 99};
  I(range_calls); I(ra[0]); I(ra[3]); I(rb[0]); I(rb[3]);
  I(((uintptr_t)align64_bss & ALIGN_MASK) == 0); I(((uintptr_t)align64_data & ALIGN_MASK) == 0); I(((uintptr_t)align64_ro & ALIGN_MASK) == 0); NL;
  return 0;
}
