/* C with the system's headers and library, as an object for the system's linker */
#include <ctype.h>
#include <errno.h>
#include <fenv.h>
#include <math.h>
#include <stdarg.h>
#include <stdatomic.h>
#include <stdbool.h>
#include <stdckdint.h>
#include <stdint.h>
#include <stdio.h>
#include <stdlib.h>
#include <string.h>
#include <time.h>
#include <unistd.h>

/* copies of N bytes, also overlapping: the bytes around them stay */
#define COPY(N) \
  memset(to, 0, sizeof to); \
  memcpy(to + 1, from + 3, N); \
  for (int i = 0; i < 64; i++) \
    bad += to[i] != (i >= 1 && i <= N ? from[i + 2] : 0); \
  for (int i = 0; i < 64; i++) \
    to[i] = from[i]; \
  memmove(to + 2, to, N); \
  for (int i = 0; i < 64; i++) \
    bad += to[i] != from[i >= 2 && i < N + 2 ? i - 2 : i];
static int copies(void) {
  static unsigned char from[64], to[64];
  int bad = 0;
  for (int i = 0; i < 64; i++)
    from[i] = (unsigned char)(i * 37 + 11);
  COPY(1) COPY(2) COPY(3) COPY(5) COPY(6) COPY(7) COPY(9) COPY(11) COPY(13) COPY(14) COPY(15) COPY(17)
  COPY(21) COPY(23) COPY(27) COPY(29) COPY(31) COPY(33) COPY(47) COPY(61)
  return bad;
}

extern char** environ;
// a list given to the C library, twice
static int format(char* buf, size_t n, const char* f, ...) {
  va_list ap, aq;
  va_start(ap, f);
  va_copy(aq, ap);
  int len = vsnprintf(NULL, 0, f, ap), r = vsnprintf(buf, n, f, aq);
  va_end(aq);
  va_end(ap);
  return len == r ? r : -1;
}
static int compares;

#undef __attribute__
#ifdef TEST_ELF_OBJECT
extern int optional_libc_check(void) __attribute__((weak));
#endif
struct __attribute__((packed)) PkPre { char a; int b; short c; };
struct PkSuf { char a; int b; short c; } __attribute__((packed));
struct AlMem { char a; int b __attribute__((aligned(16))); } __attribute__((aligned(32)));
static int al_glob __attribute__((aligned(64))) = 7;
static inline __attribute__((always_inline)) int add1(int x) { return x + 1; }
static int ctor_sum = 0;
__attribute__((constructor)) static void init_a(void) { ctor_sum += 10; }
static void init_b(void) __attribute__((constructor));
static void init_b(void) { ctor_sum += 32; }
__attribute__((destructor)) static void fini_a(void) {
  printf("fini %d\n", ctor_sum);
}

static int byLength(const void* a, const void* b) {
  const char *x = *(char* const*)a, *y = *(char* const*)b;
  compares++;
  size_t n = strlen(x), m = strlen(y);
  return n != m ? (n > m) - (n < m) : strcmp(x, y);
}

/* library functions that are operations: sqrt sets errno, memory is the call's */
__attribute__((noinline)) static double root(double* p, double y) {
  p[0] = y;
  double r = sqrt(p[1]);
  p[0] += r != r ? 1 : r;
  return p[0] * 2;
}
__attribute__((noinline)) static float rootf(float x) { return sqrtf(x) + 1; }
__attribute__((noinline)) static void rounds(double x) {
  float f = (float)x;
  double m[2] = {0, x};
  errno = 0;
  double r = root(m, 3);
  int e = errno == EDOM;
  errno = 0;
  float rf = rootf(f);
  printf("%.9g %.6g %d %d", r, rf != rf ? 0 : rf, e, errno == EDOM);
  printf(" %g %g %g %g %g", trunc(x), floor(x), ceil(x), round(x), fabs(x));
  printf(" %ld %ld %lld %lld", lrint(x), lrintf(f < 1e9f ? f : 0), llrint(x * 3), llrintf(f / 3));
  printf(" %g %g %g %g %g %g\n", truncf(f), floorf(f), ceilf(f), roundf(f), fabsf(f), fma(x, x, 1));
}

typedef struct Entry {
  struct Entry* next;
  int count;
  char word[];
} Entry;
static Entry* buckets[16];

static Entry* lookup(const char* w) {
  unsigned h = 5381;
  for (const char* p = w; *p; p++)
    h = h * 33 + (unsigned char)*p;
  Entry** e = &buckets[h % 16];
  while (*e && strcmp((*e)->word, w))
    e = &(*e)->next;
  if (!*e) {
    *e = calloc(1, sizeof(Entry) + strlen(w) + 1);
    if (!*e)
      exit(1);
    strcpy((*e)->word, w);
  }
  return *e;
}

int main(int argc, char** argv) {
#if defined(__x86_64__) && defined(__ELF__)
  _Static_assert(sizeof(__builtin_frexpl(1.0, (int*)0)) == sizeof(long double), "frexpl result");
  volatile long double value = 12.0L;
  int exponent;
  if (__builtin_frexpl(value, &exponent) != 0.75L || exponent != 4)
    return 1;
#endif
  printf("%s %d %c %5.2f %g %s\n", "args:", argc, 'x', 3.14159, 1e100, argv[1] ? argv[1] : "-");
  printf("%d %d %d %d %d %d %d %f %f %f %f %f %f %f %f %f %f\n", 1, 2, 3, 4, 5, 6, 7, .1, .2, .3, .4, .5, .6, .7, .8, .9, 1.0);
  char text[] = "the quick brown fox jumps over the lazy dog the end";
  const char* words[20];
  int n = 0;
  for (char* w = strtok(text, " "); w; w = strtok(NULL, " ")) {
    lookup(w)->count++;
    words[n++] = w;
  }
  qsort(words, n, sizeof *words, byLength);
  printf("%d compared %d, the: %d\n", n, compares > 10, lookup("the")->count);
  for (int i = 0; i < n; i++)
    printf("%s%c", words[i], i + 1 < n ? ' ' : '\n');
  char buf[64];
  int len = snprintf(buf, sizeof buf, "%08x|%-6s|%lld", 0xbeefu, "ab", -(1ll << 40));
  for (int i = 0; i < len; i++)
    buf[i] = toupper((unsigned char)buf[i]);
  puts(buf);
  printf("%.6f %.6f %.3f\n", sqrt(2.0), pow(2, 0.5), floor(-2.5));
  errno = 0;
  char* end;
  long v = strtol("123456789012345678901234567890", &end, 10);
  printf("%d %d %d\n", v > 0, errno == ERANGE, *end == 0);
  printf("%d %d\n", environ != NULL, getpid() > 1);
  fprintf(stderr, "%s", "");
  __builtin_prefetch(&al_glob, 0, 3);
  __asm__ volatile("" ::: "memory");
  if (al_glob < 0)
    __builtin_unreachable();
#ifdef TEST_ELF_OBJECT
  printf("weak %d\n", optional_libc_check ? optional_libc_check() : -1);
#endif
  printf("attrs %zu %zu %zu %zu %d %d\n", sizeof(struct PkPre), sizeof(struct PkSuf), sizeof(struct AlMem),
         _Alignof(struct AlMem), ((uintptr_t)&al_glob & 63) == 0, add1(41));
  double dv = 1.5;
  int gi = _Generic(dv, int: 1, double: 2, long double: 3, default: 4);
  int gd = _Generic((long)0, int: 1, long: 5, long long: 6, default: 0);
  int gdef = _Generic((char*)0, int: 1, default: 7);
  printf("c11 %d %d %d %d %d\n", gi, gd, gdef, isnan(dv) ? 1 : 0, isinf(dv) ? 1 : 0);
  int cr = 0;
  unsigned long ur = 0;
  bool ov1 = ckd_add(&cr, 2000000000, 2000000000);
  bool ov2 = ckd_sub(&ur, 0, -5);
  bool ov3 = ckd_mul(&ur, (unsigned long)1000000000UL, (unsigned long)1000000000UL);
  const int* ws = L"Hi";
  atomic_uint au = 10;
  unsigned old1 = atomic_fetch_add(&au, 5);
  unsigned old2 = atomic_fetch_sub(&au, 3);
  unsigned old3 = atomic_fetch_or(&au, 0x10);
  unsigned old4 = atomic_fetch_and(&au, 0x1f);
  unsigned old5 = atomic_fetch_xor(&au, 1);
  unsigned exp = 29;
  bool cas1 = atomic_compare_exchange_strong(&au, &exp, 42);
  unsigned exp2 = 99;
  bool cas2 = atomic_compare_exchange_strong(&au, &exp2, 77);
  atomic_thread_fence(memory_order_seq_cst);
  printf("c23 %d %d %d %lu %d %d %u %u %u %u %u %d %d %u %u\n", (int)ov1, (int)ov2, (int)ov3, ur, ws[0], ws[1], old1,
         old2, old3, old4, old5, (int)cas1, (int)cas2, exp2, atomic_load(&au));
  printf("ctor %d\n", ctor_sum);
  {
    extern char* stpcpy(char*, const char*);
    char sb[32];
    memset(sb, 'X', sizeof sb);
    char* p1 = strcpy(sb, "hello world");
    int c1 = strcmp(sb, "hello world") == 0;
    int c2 = strcmp(sb, "hello worlX") != 0;
    int c3 = strncmp(sb, "hello", 5) == 0;
    int c4 = strncmp(sb, "xxxxx", 0) == 0;
    char* p2 = stpcpy(sb, "abc");
    int c5 = (p2 == sb + 3) && strcmp(sb, "abc") == 0;
    strcpy(sb, "");
    int c6 = strcmp(sb, "") == 0 && strcmp("", sb) == 0;
    sb[0] = (char)0xff;
    sb[1] = 0;
    int c7 = strcmp(sb, "") > 0 && strcmp("", sb) < 0;
    memset(sb, 'Z', 10);
    strncpy(sb, "hi", 6);
    int c8 = sb[0] == 'h' && sb[1] == 'i' && sb[2] == 0 && sb[5] == 0 && sb[6] == 'Z';
    strncpy(sb, "abcdef", 3);
    int c9 = sb[0] == 'a' && sb[1] == 'b' && sb[2] == 'c' && sb[3] == 0;
    const char* s = "hello";
    printf("str %zu %zu %zu %d %d %d %d %d %d %d %d %d %d %d %d %d %d\n", strlen("hello"), strlen(""),
           strlen(s + 2), p1 == sb, c1, c2, c3, c4, c5, c6, c7, c8, c9, (int)(strchr(s, 'l') - s),
           (int)(strchr(s, '\0') - s), strchr(s, 'z') == NULL,
           (strcmp("abc", "abd") < 0) + (strcmp("abd", "abc") > 0) * 2 + (strcmp("abc", "abc") == 0) * 4);
  }
  printf("copies %d\n", copies());
  char shown[160];
  int chars = format(shown, sizeof shown, "%d %s %g %lld %c %Lg %f %d %g %u %g %g %g %g %g %g|", -1, "two", 3.5, 4000000000000ll, '5', 6.25L, 7.0, 8, 9.5,
                   10u, 11.0, 12.5, 13.0, 14.0, 15.0, 16.0);
  printf("%d %s\n", chars, shown);
  fesetround(FE_UPWARD);
  printf("up %ld %ld\n", lrint(ctor_sum + 0.25), lrintf(-1.75f));
  fesetround(FE_TONEAREST);
  static const double ds[] = {0.0, -0.0, 2.25, -2.5, 0.5, -0.5, 1e10, 7.75, 3.5, -1.5};
  for (size_t i = 0; i < sizeof ds / sizeof *ds; i++)
    rounds(ds[i]);
  fputs("done\n", stdout);
  return fflush(stdout) ? EXIT_FAILURE : 0;
}
