// only: avr
// error: long double is not supported yet
long double f(void);
int main(void) { return f() > 1; }
