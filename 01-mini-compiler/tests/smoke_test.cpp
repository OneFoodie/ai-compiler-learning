#include <string>

#include "mini/version.h"
#include "test_framework.h"

// 环境自检：确认构建、链接与测试框架可用，可按需删除
TEST(smoke_arithmetic) {
  CHECK_EQ(1 + 1, 2);
}

TEST(smoke_core_library_links) {
  CHECK_TRUE(std::string(mini::version()).size() > 0);
}
