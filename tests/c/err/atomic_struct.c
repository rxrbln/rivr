// error: '_Atomic' P is not supported yet
struct P {
  int x, y, z;
};
_Atomic struct P p;
int main(void) { return 0; }
