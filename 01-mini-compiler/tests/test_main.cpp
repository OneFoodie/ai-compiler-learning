#include "test_framework.h"

int main() {
  std::cout << "running mini-compiler tests\n\n";
  return mini::test::runAll();
}
