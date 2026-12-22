// error: the attribute 'ifunc' is not supported yet
int f(void) __attribute__((ifunc("g")));
int main(void) { return 0; }
