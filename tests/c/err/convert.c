// error: initializer: *i64 from i64 needs a cast
int main(void) {
  long long* p = 5LL;
  return *p != 0;
}
