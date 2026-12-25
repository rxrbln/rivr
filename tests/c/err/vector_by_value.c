// error: by value in a function that is not static is not supported yet
typedef int V __attribute__((vector_size(16)));
struct P {
  V v;
};
int first(struct P p) { return p.v[0]; }
