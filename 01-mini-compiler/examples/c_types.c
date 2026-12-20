#include <stdio.h>

int main() {
  int a = 7;
  int b = 2;
  printf("div=%d mod=%d\n", a / b, a % b);

  unsigned int u = 0;
  u = u - 1;
  printf("u=%u\n", u);

  signed char sc = 127;
  sc = sc + 1;
  printf("sc=%d\n", sc);

  unsigned char uc = 255;
  uc = uc + 1;
  printf("uc=%u\n", uc);

  int big = 2147483647;
  big = big + 1;
  printf("big=%d\n", big);

  float f = 1.0 / 3.0;
  double d = 1.0 / 3.0;
  printf("f=%.6f d=%.10f\n", f, d);

  bool flag = 5;
  printf("flag=%d\n", flag);

  printf("casts=%d %d %d\n", (int)3.9, (unsigned char)300, (signed char)200);
  printf("sizes=%d %d %d %d %d %d %d\n", sizeof(char), sizeof(short),
         sizeof(int), sizeof(long), sizeof(long long), sizeof(float),
         sizeof(double));

  char ch = 'A';
  printf("ch=%c\n", ch);

  unsigned int bit = 1u << 31;
  printf("bit=%u shr=%u\n", bit, bit >> 1);

  long long ll = 1000000000000LL;
  printf("ll=%lld\n", ll);
  return 0;
}
