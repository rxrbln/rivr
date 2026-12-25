// error: invalid operand
typedef int V __attribute__((vector_size(16)));
int f(V* a) { return !*a; }
