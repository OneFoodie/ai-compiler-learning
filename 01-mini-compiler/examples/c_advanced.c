#include <stdio.h>

typedef int i32;
typedef unsigned long long u64;
typedef struct Point Point;
typedef int Vec3[3];

enum Color { RED, GREEN = 5, BLUE };

struct Point {
  int x;
  int y;
};

struct Node {
  int value;
  struct Node *next;
};

struct Box {
  Point p;
  int tag;
};

int g_count = 10;
Point g_pt = {5, 6};
int g_arr[3] = {7, 8, 9};

int *pick_ptr(int *a, int i) { return a + i; }

const char *greet() { return "hi"; }

int sum_array(int *arr, int n) {
  int s = 0;
  for (int i = 0; i < n; i++) {
    s += arr[i];
  }
  return s;
}

void swap(int *a, int *b) {
  int t = *a;
  *a = *b;
  *b = t;
}

int add_points(Point *a, Point *b) {
  return a->x + b->x + a->y + b->y;
}

void print_str(const char *s) {
  printf("[%s]\n", s);
}

int fact(int n) {
  if (n <= 1) return 1;
  return n * fact(n - 1);
}

int sum_rec(int n) {
  int local[2];
  local[0] = n;
  if (n <= 1) return local[0];
  return local[0] + sum_rec(n - 1);
}

int main() {
  i32 nums[5] = {1, 2, 3, 4, 5};
  printf("sum=%d\n", sum_array(nums, 5));
  printf("sizeof nums=%d elem=%d\n", (int)sizeof(nums), (int)sizeof(nums[0]));

  int a = 10;
  int b = 20;
  int *pa = &a;
  int *pb = &b;
  *pa = *pa + 5;
  swap(&a, &b);
  printf("swap=%d %d\n", a, b);

  int *base = nums;
  int *tail = nums + 4;
  printf("pdiff=%d idxval=%d\n", (int)(tail - base), *(base + 2));
  int *it = nums;
  it += 2;
  printf("it=%d\n", *it);

  struct Point pt = {3, 4};
  pt.x = pt.x + 10;
  Point pt2 = {1, 2};
  Point pt3;
  pt3 = pt2;
  pt3.y = 9;
  Point *pp = &pt;
  pp->x += 5;
  printf("pt=%d,%d pt2=%d,%d pt3=%d,%d\n", pt.x, pt.y, pt2.x, pt2.y, pt3.x,
         pt3.y);
  printf("add_points=%d sizeofPoint=%d sizeofptr=%d\n",
         add_points(&pt, &pt2), (int)sizeof(Point), (int)sizeof(int *));

  Point pts[2] = {{1, 2}, {7, 8}};
  pts[1].x = 70;
  Point *pp2 = pts + 1;
  printf("pts=%d %d %d pp2=%d\n", pts[0].x, pts[1].x, pts[1].y, pp2->x);

  enum Color c = GREEN;
  if (c == GREEN) {
    printf("enum=%d %d %d\n", RED, c, BLUE);
  }

  int m[2][3] = {{1, 2, 3}, {4, 5, 6}};
  printf("m=%d %d sizeofm=%d\n", m[1][2], *(*(m + 1) + 0), (int)sizeof(m));

  char msg[8] = "hello";
  char *s = msg;
  s[0] = 'H';
  printf("msg=%s size=%d\n", msg, (int)sizeof(msg));

  int **ppp = &pb;
  **ppp = 77;
  printf("b=%d\n", b);

  struct Node n1;
  struct Node n2;
  n1.value = 1;
  n1.next = &n2;
  n2.value = 2;
  n2.next = 0;
  struct Node *cur = &n1;
  int total = 0;
  while (cur != 0) {
    total += cur->value;
    cur = cur->next;
  }
  printf("list=%d\n", total);

  u64 big = 1000000ULL;
  printf("big=%llu sizeofu64=%d\n", big, (int)sizeof(u64));

  int k = 5;
  int old = k++;
  int newv = ++k;
  printf("inc=%d %d %d\n", old, newv, k);

  int *np = 0;
  if (np == 0) printf("null ok\n");

  int idx = 0;
  nums[idx++] = 9;
  printf("idx=%d nums0=%d\n", idx, nums[0]);

  Vec3 v = {4, 5, 6};
  printf("v=%d %d\n", v[0], v[2]);

  print_str("abc");
  printf("fact=%d sum_rec=%d\n", fact(6), sum_rec(5));

  printf("global=%d %d %d\n", g_count, g_arr[2], g_pt.x + g_pt.y);
  g_count += 5;
  printf("global2=%d\n", g_count);
  int *found = pick_ptr(nums, 3);
  printf("found=%d\n", *found);
  char *str = "hello";
  printf("str=%s %c\n", str, str[1]);
  printf("greet=%s\n", greet());

  long long addr = (long long)&a;
  int *via = (int *)addr;
  *via = 123;
  printf("castptr=%d\n", a);

  struct Box box;
  box.p.x = 11;
  box.p.y = 22;
  box.tag = 3;
  struct Box box2 = box;
  box2.p.x = 99;
  printf("box=%d,%d,%d box2=%d,%d\n", box.p.x, box.p.y, box.tag, box2.p.x,
         box2.p.y);
  printf("pick=%d\n", *pick_ptr(nums, 1));
  return 0;
}
