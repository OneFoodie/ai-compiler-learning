#pragma once

#include <exception>
#include <functional>
#include <iostream>
#include <string>
#include <vector>

// 轻量测试框架：零外部依赖，支持 TEST / CHECK_TRUE / CHECK_FALSE / CHECK_EQ
namespace mini::test {

struct Case {
  std::string name;
  std::function<void()> fn;
};

inline std::vector<Case>& registry() {
  static std::vector<Case> cases;
  return cases;
}

inline int& failureCount() {
  static int count = 0;
  return count;
}

struct Registrar {
  Registrar(const char* name, std::function<void()> fn) {
    registry().push_back({name, std::move(fn)});
  }
};

inline int runAll() {
  int failedCases = 0;
  for (const auto& c : registry()) {
    const int before = failureCount();
    try {
      c.fn();
    } catch (const std::exception& e) {
      ++failureCount();
      std::cerr << "  exception: " << e.what() << "\n";
    }
    if (failureCount() == before) {
      std::cout << "[ PASS ] " << c.name << "\n";
    } else {
      std::cout << "[ FAIL ] " << c.name << "\n";
      ++failedCases;
    }
  }
  const int total = static_cast<int>(registry().size());
  std::cout << "\n" << total - failedCases << " passed, " << failedCases
            << " failed (" << failureCount() << " failed checks)\n";
  return failedCases == 0 ? 0 : 1;
}

template <typename A, typename B>
void checkEq(const A& actual, const B& expected, const char* actualExpr,
             const char* expectedExpr, const char* file, int line) {
  if (actual == expected) return;
  ++failureCount();
  std::cerr << "  " << file << ":" << line << " CHECK_EQ failed: " << actualExpr
            << " == " << expectedExpr << "\n";
}

}  // namespace mini::test

#define TEST(name)                                              \
  static void name();                                           \
  static const ::mini::test::Registrar reg_##name(#name, name); \
  static void name()

#define CHECK_TRUE(cond)                                                     \
  do {                                                                       \
    if (!(cond)) {                                                           \
      ++::mini::test::failureCount();                                        \
      std::cerr << "  " << __FILE__ << ":" << __LINE__                       \
                << " CHECK_TRUE failed: " #cond "\n";                        \
    }                                                                        \
  } while (0)

#define CHECK_FALSE(cond)                                                    \
  do {                                                                       \
    if (cond) {                                                              \
      ++::mini::test::failureCount();                                        \
      std::cerr << "  " << __FILE__ << ":" << __LINE__                       \
                << " CHECK_FALSE failed: " #cond "\n";                       \
    }                                                                        \
  } while (0)

#define CHECK_EQ(actual, expected)                                          \
  ::mini::test::checkEq((actual), (expected), #actual, #expected, __FILE__, \
                        __LINE__)
