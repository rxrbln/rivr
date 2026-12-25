// error: does not convert to lanes of f32 without loss
typedef float F __attribute__((vector_size(16)));
void scale(F* f) { *f = *f * 0.1; }
