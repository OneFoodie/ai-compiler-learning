cmake_minimum_required(VERSION 3.20)
project(mini_newpm LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

# 本地 llvm-project 构建目录（需先用 Release 构建过 opt / llvm-as 等目标）
if(NOT DEFINED LLVM_BUILD_DIR)
  set(LLVM_BUILD_DIR "${CMAKE_CURRENT_SOURCE_DIR}/../llvm-build" CACHE PATH "本地 llvm-project 构建目录")
endif()

find_package(LLVM REQUIRED CONFIG
  PATHS "${LLVM_BUILD_DIR}/lib/cmake/llvm"
  NO_DEFAULT_PATH
)
message(STATUS "Found LLVM ${LLVM_PACKAGE_VERSION} in ${LLVM_BUILD_DIR}")

include_directories(SYSTEM ${LLVM_INCLUDE_DIRS})
separate_arguments(LLVM_DEFINITIONS_LIST NATIVE_COMMAND ${LLVM_DEFINITIONS})
add_definitions(${LLVM_DEFINITIONS_LIST})

if(MSVC)
  add_compile_options(/W4 /permissive- /utf-8 /wd4819 /wd4702)
else()
  add_compile_options(-Wall -Wextra -Wpedantic)
endif()

llvm_map_components_to_libnames(LLVM_LIBS
  core
  support
  irreader
  asmparser
  bitwriter
  analysis
  transformutils
  passes
)

add_library(mini_newpm_passes STATIC
  src/mini_gvn.cpp
  src/mini_licm.cpp
  src/mini_fold.cpp
  src/mini_dce.cpp
  src/mini_sccp.cpp
  src/mini_adce.cpp
  src/mini_loop_vectorize.cpp
  src/mini_mem2reg.cpp
  src/mini_global_to_ssa.cpp
  src/mini_inline.cpp
  src/mini_lsr.cpp
  src/mini_unroll.cpp
  src/pipeline.cpp
)
target_include_directories(mini_newpm_passes PUBLIC ${CMAKE_CURRENT_SOURCE_DIR}/include)
target_link_libraries(mini_newpm_passes PUBLIC ${LLVM_LIBS})

add_executable(mini-newpm src/newpm_main.cpp)
target_link_libraries(mini-newpm PRIVATE mini_newpm_passes ${LLVM_LIBS})

enable_testing()

add_executable(newpm_tests
  tests/test_main.cpp
  tests/newpm_test.cpp
)
target_include_directories(newpm_tests PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/../01-mini-compiler/tests)
target_link_libraries(newpm_tests PRIVATE mini_newpm_passes ${LLVM_LIBS})
add_test(NAME newpm_tests COMMAND newpm_tests)

add_test(NAME mini_newpm_cli
  COMMAND mini-newpm ${CMAKE_CURRENT_SOURCE_DIR}/examples/demo.ll --stats
)

add_test(NAME mini_newpm_vectorize_cli
  COMMAND mini-newpm ${CMAKE_CURRENT_SOURCE_DIR}/examples/vectorize.ll
          "--passes=function(mini-loop-vectorize)" --stats
)
