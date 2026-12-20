#include <stdio.h>

// 纯 C 风格输入示例：与 examples/hello.mini 输出一致
double fib(double n) {
  double a = 0;
  double b = 1;
  double i = 0;
  while (i < n) {
    printf("%.0f\n", a);
    double next = a + b;
    a = b;
    b = next;
    i = i + 1;
  }
  return a;
}

int main(void) {
  fib(5);
  return 0;
}
