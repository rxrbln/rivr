/* tests of the low half of 64-bit values in memory with negative masks */
#include "rt.h"
#define N __attribute__((noinline))

N int cond(long long* p) { return (int)*p & -10 ? 1 : 0; }
N int zero(long long* p) { return ((int)*p & -10) == 0; }
N int branch(long long* p) {
    if ((int)*p & -256)
        return 7;
    return 9;
}
N int uns(unsigned long long* p) { return ((unsigned)*p & 0x80000000u) != 0; }
N int field(long long* p, int i) { return ((int)p[i] & -4096) != 0; }
N int whole(long long* p) { return (*p & -10) != 0; }
N int positive(long long* p) { return ((int)*p & 0x7f0) != 0; }
N int word(int* p) { return (*p & -10) != 0; }

int main(void) {
    long long v[] = {0, 9, 16, 1ll << 40, (1ll << 40) + 9, (1ll << 40) + 16, 1ll << 31, -1ll << 32, -1};
    for (int i = 0; i < (int)(sizeof v / sizeof *v); i++) {
        I(cond(v + i)), I(zero(v + i)), I(branch(v + i)), I(uns((unsigned long long*)v + i));
        I(field(v, i)), I(whole(v + i)), I(positive(v + i));
        int w = v[i];
        I(word(&w));
        NL;
    }
    return 0;
}
