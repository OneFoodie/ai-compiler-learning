#include <stdio.h>

typedef struct Point {
  int x;
  int y;
} Point;

int g_seed = 7;
double g_factor = 2.5;

int sum_array(int *arr, int n) {
  int s = 0;
  for (int i = 0; i < n; i++) {
    s += arr[i];
  }
  return s;
}

int accumulate(Point *pts, int n, int factor) {
  int total = 0;
  for (int i = 0; i < n; i++) {
    Point *p = pts + i;
    p->x += factor;
    p->y -= factor / 2;
    total += p->x * 2 + p->y;
  }
  return total;
}

int dot(Point *a, Point *b) {
  return a->x * b->x + a->y * b->y;
}

int combine(int a, int b, int c, int d, int e, int f) {
  return a + b * 2 + c * 3 + d * 4 + e * 5 + f * 6;
}

long long fib(int n) {
  if (n <= 1) return n;
  return fib(n - 1) + fib(n - 2);
}

int popcount(unsigned int v) {
  int c = 0;
  while (v != 0) {
    c += (int)(v & 1u);
    v >>= 1;
  }
  return c;
}

double poly(double x, int n) {
  double result = 1.0;
  double term = 1.0;
  for (int i = 1; i <= n; i++) {
    term *= x;
    result += term / (double)i;
  }
  return result;
}

int str_len(char *s) {
  int n = 0;
  while (s[n] != 0) {
    n++;
  }
  return n;
}

int *pick(int *arr, int idx) {
  return arr + idx;
}

int main() {
  int nums[6] = {4, 8, 15, 16, 23, 42};
  printf("sum=%d\n", sum_array(nums, 6));

  Point pts[3] = {{1, 2}, {3, 4}, {5, 6}};
  int acc = accumulate(pts, 3, 4);
  printf("acc=%d p0=%d,%d p2=%d,%d\n", acc, pts[0].x, pts[0].y, pts[2].x,
         pts[2].y);

  int dotv = dot(&pts[0], &pts[2]);
  printf("dot=%d\n", dotv);

  printf("combine=%d\n", combine(1, 2, 3, 4, 5, 6));
  printf("fib=%lld\n", fib(8));

  int bits = popcount(0xF0F0u);
  printf("bits=%d\n", bits);

  double r = poly(1.5, 5);
  printf("poly=%.4f\n", r);

  char word[16] = "compiler";
  printf("len=%d word=%s\n", str_len(word), word);

  int *sel = pick(nums, 3);
  printf("pick=%d\n", *sel);
  printf("global=%d %.2f\n", g_seed, g_factor);
  g_seed += 5;
  printf("global2=%d\n", g_seed);
  return 0;
}
