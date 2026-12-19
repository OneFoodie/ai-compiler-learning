cmake_minimum_required(VERSION 3.20)
project(mini_llvm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

# 复用 01-mini-compiler 的前端（词法 / 语法 / 语义），不重复实现
set(MINI_DIR ${CMAKE_CURRENT_SOURCE_DIR}/../01-mini-compiler)

add_library(mini_frontend STATIC
  ${MINI_DIR}/src/token.cpp
  ${MINI_DIR}/src/diagnostic.cpp
  ${MINI_DIR}/src/lexer.cpp
  ${MINI_DIR}/src/parser.cpp
  ${MINI_DIR}/src/resolver.cpp
)
target_include_directories(mini_frontend PUBLIC ${MINI_DIR}/include)

add_library(llvm_emitter STATIC
  src/llvm_emitter.cpp
)
target_include_directories(llvm_emitter PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(llvm_emitter PUBLIC mini_frontend)

add_executable(mini_llvm src/main.cpp)
target_link_libraries(mini_llvm PRIVATE llvm_emitter)

add_library(ir_optimizer STATIC
  src/ir_optimizer.cpp
)
target_include_directories(ir_optimizer PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)

add_executable(mini_opt src/opt_main.cpp)
target_link_libraries(mini_opt PRIVATE ir_optimizer)

enable_testing()

add_executable(emitter_tests
  tests/test_main.cpp
  tests/emitter_test.cpp
)
target_include_directories(emitter_tests PRIVATE ${MINI_DIR}/tests)
target_link_libraries(emitter_tests PRIVATE llvm_emitter)
add_test(NAME emitter_tests COMMAND emitter_tests)

add_executable(optimizer_tests
  tests/test_main.cpp
  tests/optimizer_test.cpp
)
target_include_directories(optimizer_tests PRIVATE ${MINI_DIR}/tests)
target_link_libraries(optimizer_tests PRIVATE llvm_emitter ir_optimizer)
add_test(NAME optimizer_tests COMMAND optimizer_tests)
