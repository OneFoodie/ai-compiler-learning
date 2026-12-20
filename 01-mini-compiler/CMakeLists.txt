cmake_minimum_required(VERSION 3.20)
project(mini_compiler LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# 核心库：后续把 lexer / parser / resolver / compiler / vm 的实现文件加到这里
add_library(mini_core
  src/version.cpp
  src/value.cpp
  src/token.cpp
  src/diagnostic.cpp
  src/lexer.cpp
  src/parser.cpp
  src/resolver.cpp
  src/chunk.cpp
  src/compiler.cpp
  src/vm.cpp
  src/c_parser.cpp
  src/c_typecheck.cpp
  src/x64_codegen.cpp
  src/x64_native.cpp
)
target_include_directories(mini_core PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(mini src/main.cpp)
target_link_libraries(mini PRIVATE mini_core)

enable_testing()

# 测试可执行文件：后续把新的测试文件加到这里
add_executable(mini_tests
  tests/test_main.cpp
  tests/smoke_test.cpp
  tests/value_test.cpp
  tests/lexer_test.cpp
  tests/parser_test.cpp
  tests/resolver_test.cpp
  tests/compiler_test.cpp
  tests/vm_test.cpp
  tests/boundary_test.cpp
  tests/c_frontend_test.cpp
)
target_include_directories(mini_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/tests)
target_compile_definitions(mini_tests PRIVATE MINI_SOURCE_DIR="${CMAKE_CURRENT_SOURCE_DIR}")
target_link_libraries(mini_tests PRIVATE mini_core)
add_test(NAME mini_tests COMMAND mini_tests)
