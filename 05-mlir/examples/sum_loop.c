// P3-2 示例：函数、变量、while 循环、if/else、函数调用、print、return
int sum_to(int n) {
  int s = 0;
  int i = 1;
  while (i <= n) {
    s = s + i;
    i = i + 1;
  }
  print(s);
  return s;
}

int max2(int a, int b) {
  int r = a;
  if (b > a) {
    r = b;
  } else {
    r = r + 0;
  }
  return r;
}

int main() {
  int total = sum_to(5);
  int larger = max2(total, 12);
  print(larger);
  return larger;
}
