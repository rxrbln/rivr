// error: invalid operands
typedef int V __attribute__((vector_size(16)));
typedef short S __attribute__((vector_size(16)));
void add(V* v, S* s) { *v = *v + *s; }
