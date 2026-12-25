// error: in '...' is not supported yet
typedef int V __attribute__((vector_size(16)));
void print(const char* f, ...);
void show(V* v) { print("", *v); }
