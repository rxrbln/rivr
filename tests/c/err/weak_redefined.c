// error: redefinition of 'f'
__attribute__((weak)) int f(void) { return 1; }
int f(void) { return 2; }
