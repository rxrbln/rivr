// not-on: x86-64 x86-64-krnl
// error: long double is not supported yet
long double f(void);
int main(void) { return f() > 1; }
