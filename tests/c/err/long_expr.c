// error: expression too long
#define X10(x) x x x x x x x x x x
int f(int x) { return x X10(X10(X10(X10(X10(X10(+ x)))))); }
