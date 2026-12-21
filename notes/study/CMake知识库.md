# CMake 知识库

> 对应学习路线：入门阶段第 1–2 周。
>
> 目标：掌握 CMake 的核心模型与现代写法，能够独立构建 C++ 项目、组织库与可执行文件、接入外部依赖，并理解 LLVM/MLIR 工程的 CMake 组织方式。

---

## 1. CMake 是什么

CMake 不是编译器，也不是直接执行编译的构建工具，而是一个 **构建系统生成器（Build System Generator）**：

```text
CMakeLists.txt
     │  cmake -S . -B build（配置 + 生成）
     ▼
构建系统文件（Visual Studio .sln/.vcxproj、Ninja build.ninja、Makefile、Xcode 工程等）
     │  cmake --build build（调用底层构建工具）
     ▼
目标文件 / 静态库 / 动态库 / 可执行文件
```

核心特点：

- **跨平台**：Windows / Linux / macOS 可用同一套配置。
- **生成器无关**：可生成 Visual Studio、Ninja、Makefiles、Xcode 等工程。
- **目标（Target）为中心**：现代 CMake 围绕 target 管理源文件、头文件路径、编译选项、依赖关系和链接库。
- **支持复杂工程**：多子项目、外部依赖、测试、安装、打包、交叉编译。
- **事实标准**：LLVM、MLIR、PyTorch、Triton、OpenCV、Protobuf 等大量 C++ 项目使用 CMake。

### 1.1 常见构建工具对比

| 工具 | 定位 |
|---|---|
| CMake | 生成构建系统 |
| Ninja | 高性能、跨平台构建执行器，单配置 |
| Make | Unix 传统构建工具，单配置 |
| Visual Studio MSBuild | Windows/VS 多配置构建系统 |
| Meson | 另一套现代构建系统生成器 |
| Bazel | Google 风格的大规模 monorepo 构建系统 |

---

## 2. 最小工作流与命令速查

### 2.1 最小 CMakeLists.txt

```cmake
cmake_minimum_required(VERSION 3.20)
project(hello LANGUAGES CXX)

add_executable(hello main.cpp)
target_compile_features(hello PRIVATE cxx_std_17)
```

### 2.2 配置、构建、测试、安装

```powershell
# 配置（推荐 out-of-source，构建目录放在源目录之外或 build/ 下）
cmake -S . -B build -G "Ninja" -DCMAKE_BUILD_TYPE=Release

# 构建
cmake --build build --config Release --parallel 8

# 只构建指定目标
cmake --build build --config Release --target hello

# 运行测试
ctest --test-dir build -C Release --output-on-failure

# 安装到指定前缀
cmake --install build --config Release --prefix install

# 重新配置（CMake 3.24+）
cmake --fresh -S . -B build
```

Windows 上如果没有 Ninja，可以使用 Visual Studio 生成器：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release --parallel 8
```

### 2.3 常用全局选项

| 选项 | 作用 |
|---|---|
| `-S <dir>` | 源码目录 |
| `-B <dir>` | 构建目录 |
| `-G <generator>` | 指定生成器，如 `Ninja`、`Visual Studio 18 2026` |
| `-A <arch>` | 目标架构，如 `x64`、`ARM64` |
| `-D<VAR>=<VALUE>` | 设置缓存变量 |
| `-DCMAKE_BUILD_TYPE=Debug/Release` | 单配置生成器的构建类型 |
| `-DCMAKE_CXX_COMPILER=...` | 指定编译器 |
| `-DCMAKE_PREFIX_PATH=...` | 依赖查找前缀路径 |
| `--config Release` | 多配置生成器（VS/Xcode）的构建配置 |
| `--target <name>` | 指定构建目标 |
| `--parallel N` | 并行构建数 |
| `--fresh` | 忽略已有缓存重新配置（3.24+） |
| `--trace` / `--trace-expand` | 跟踪 CMake 执行过程 |
| `--debug-find` | 调试 `find_package/find_path` 查找过程 |

---

## 3. CMake 语言基础

### 3.1 基本语法

- CMake 命令不区分大小写（推荐小写）：`add_executable(...)`。
- 变量名区分大小写：`CMAKE_BUILD_TYPE`。
- 参数用空格分隔，字符串用双引号括起。
- `#` 开头为注释。
- 命令通过括号调用，每条命令通常独占一行。

```cmake
# 注释
set(MY_SOURCES main.cpp util.cpp)
message(STATUS "sources = ${MY_SOURCES}")
```

### 3.2 变量与作用域

```cmake
set(NORMAL_VAR "value")                         # 普通变量（当前作用域）
set(CACHE_VAR "value" CACHE STRING "说明")     # 缓存变量（写入 CMakeCache.txt）
option(ENABLE_TESTS "是否构建测试" ON)           # 布尔缓存变量
set(ENV{PATH} "$ENV{PATH}:/extra/bin")          # 环境变量
unset(NORMAL_VAR)
```

变量引用：`${VAR}`；嵌套引用：`${${NAME}}`。

作用域规则：

- 目录作用域：父目录变量会继承到子目录；子目录 `set` 默认不会回传。
- 函数作用域：函数内 `set` 默认不影响调用者，需要 `set(VAR value PARENT_SCOPE)`。
- 宏（`macro`）没有独立作用域，类似文本替换，使用时注意参数和变量污染。
- `include()` 不创建新作用域。
- `add_subdirectory()` 创建子目录作用域。

```cmake
function(set_answer outVar)
  set(result 42 PARENT_SCOPE)
endfunction()

set_answer(ans)
message(STATUS "ans=${ans}")
```

### 3.3 列表

CMake 的列表本质是分号分隔字符串：

```cmake
set(SRCS a.cpp b.cpp c.cpp)
list(APPEND SRCS d.cpp)
list(REMOVE_ITEM SRCS b.cpp)
list(LENGTH SRCS n)
foreach(src IN LISTS SRCS)
  message(STATUS "source: ${src}")
endforeach()
```

注意：

- 变量展开 `${SRCS}` 在参数里会按分号展开成多个参数。
- 路径含空格时使用引号；列表元素含分号时要注意转义。
- 空元素会被忽略，不能依赖空字符串占位。

### 3.4 条件判断

```cmake
if(CMAKE_BUILD_TYPE STREQUAL "Debug")
  # ...
elseif(UNIX AND NOT APPLE)
  # Linux
elseif(WIN32)
  # Windows
endif()

if(TARGET mylib)
  # 目标存在
endif()

if(DEFINED MY_VAR)
  # 变量已定义
endif()
```

常用判断：

- `WIN32`、`APPLE`、`UNIX`、`LINUX`
- `CMAKE_SYSTEM_NAME`：`Windows`、`Linux`、`Darwin`
- `MSVC`、`GNU`、`Clang`
- `TARGET <name>`、`COMMAND <name>`、`EXISTS <path>`
- `STREQUAL`、`EQUAL`、`LESS`、`GREATER`
- `AND`、`OR`、`NOT`

### 3.5 函数、宏与 include

```cmake
function(my_func arg)
  message(STATUS "arg=${arg}")
endfunction()

macro(my_macro arg)
  message(STATUS "macro arg=${arg}")
endmacro()

include(CMakePrintHelpers)
add_subdirectory(src)
```

`include()` 常用于引入 `.cmake` 模块（如 `GNUInstallDirs`、`GoogleTest`、`FetchContent`）；`add_subdirectory()` 用于组织子工程。

### 3.6 生成表达式（Generator Expressions）

生成表达式在 **生成阶段** 才求值，常用于配置相关、平台相关、安装/构建接口区分：

```cmake
target_compile_definitions(app PRIVATE
  $<$<CONFIG:Debug>:DEBUG_BUILD>
)

target_include_directories(mylib PUBLIC
  $<BUILD_INTERFACE:${CMAKE_CURRENT_SOURCE_DIR}/include>
  $<INSTALL_INTERFACE:include>
)

target_sources(app PRIVATE
  $<$<COMPILE_LANGUAGE:CXX>:src/cpp_part.cpp>
)
```

常见表达式：

| 表达式 | 含义 |
|---|---|
| `$<CONFIG:Release>` | 当前配置是否为 Release |
| `$<BOOL:...>` | 转换为 0/1 |
| `$<IF:cond,true_val,false_val>` | 条件选择 |
| `$<BUILD_INTERFACE:...>` | 仅构建时生效 |
| `$<INSTALL_INTERFACE:...>` | 仅安装后生效 |
| `$<TARGET_FILE:tgt>` | 目标产物路径 |
| `$<TARGET_PROPERTY:tgt,PROP>` | 目标属性 |
| `$<COMPILE_LANGUAGE:CXX>` | 当前编译语言判断 |

---

## 4. 目标模型与现代 CMake

现代 CMake 的核心思想：**一切围绕 target，依赖关系通过 target 的 usage requirements 自动传递。**

### 4.1 可执行文件与库

```cmake
add_executable(app main.cpp)

add_library(mylib STATIC
  src/a.cpp
  src/b.cpp
)

add_library(mylib_shared SHARED src/a.cpp)
add_library(header_only INTERFACE)
add_library(obj_lib OBJECT src/obj.cpp)
add_library(mylib::mylib ALIAS mylib)   # 命名空间别名
```

常见库类型：

| 类型 | 说明 |
|---|---|
| `STATIC` | 静态库 `.a`/`.lib` |
| `SHARED` | 动态库 `.so`/`.dylib`/`.dll` |
| `MODULE` | 插件式模块，不参与常规链接 |
| `OBJECT` | 只生成目标文件，不归档 |
| `INTERFACE` | 只有接口/头文件/使用要求，无源码产物 |
| `IMPORTED` | 外部已存在的目标 |
| `ALIAS` | 给已有 target 起别名，不可安装 |

### 4.2 目标源文件与属性

```cmake
target_sources(mylib PRIVATE
  src/parser.cpp
  src/lexer.cpp
)

target_include_directories(mylib
  PUBLIC  ${CMAKE_CURRENT_SOURCE_DIR}/include
  PRIVATE ${CMAKE_CURRENT_SOURCE_DIR}/src
)

target_compile_definitions(mylib PUBLIC MYLIB_ENABLE_OPT=1)
target_compile_options(mylib PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4>)
target_compile_features(mylib PUBLIC cxx_std_17)

set_target_properties(mylib PROPERTIES
  OUTPUT_NAME mylib
  POSITION_INDEPENDENT_CODE ON
)
```

### 4.3 PUBLIC / PRIVATE / INTERFACE

这是现代 CMake 最重要的概念：

| 关键字 | 对当前目标生效 | 对依赖它的下游目标传递 |
|---|---|---|
| `PRIVATE` | 是 | 否 |
| `PUBLIC` | 是 | 是 |
| `INTERFACE` | 否 | 是（通常用于 header-only 库） |

示例：

```cmake
add_library(mylib STATIC src/a.cpp)
target_include_directories(mylib
  PUBLIC  include      # 下游也需要这些头文件
  PRIVATE src          # 仅 mylib 内部实现需要
)
target_link_libraries(mylib
  PUBLIC  Threads::Threads   # 下游链接 mylib 时也需要线程库
  PRIVATE fmt::fmt           # 仅内部实现使用，下游无需知道
)
```

使用 `target_link_libraries` 时优先链接 **带命名空间的 imported/alias target**（如 `LLVM::LLVM`、`MLIR::MLIRIR`、`Threads::Threads`），而不是裸库名或路径。

### 4.4 反模式：全局命令

不推荐：

```cmake
include_directories(include)          # 污染所有目标
link_directories(/some/lib)           # 难维护、不可移植
link_libraries(foo bar)               # 全局链接
add_definitions(-DFOO)                # 全局宏污染
```

推荐：

```cmake
target_include_directories(mylib PUBLIC include)
target_link_libraries(mylib PRIVATE foo::foo bar::bar)
target_compile_definitions(mylib PRIVATE FOO)
```

除非构建系统/第三方要求，否则优先使用 `target_*` 系列命令。

---

## 5. 构建配置、编译器与 C++ 标准

### 5.1 构建类型

单配置生成器（Makefiles/Ninja）：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
```

多配置生成器（Visual Studio/Xcode）：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" -A x64
cmake --build build --config Release
```

常见配置：

| 配置 | 含义 |
|---|---|
| `Debug` | 调试信息、无优化、启用断言 |
| `Release` | 优化、关闭断言、可能启用 LTO |
| `RelWithDebInfo` | 优化 + 调试信息 |
| `MinSizeRel` | 优化体积 |

注意：多配置生成器会忽略 `CMAKE_BUILD_TYPE`，必须通过 `--config` 或 `CMAKE_CONFIGURATION_TYPES` 指定。

### 5.2 指定 C++ 标准

推荐方式（target 级）：

```cmake
target_compile_features(mylib PUBLIC cxx_std_17)
```

全局方式：

```cmake
set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)   # 禁用 GNU 扩展，使用纯标准
```

### 5.3 编译器警告与 MSVC UTF-8

```cmake
if(MSVC)
  target_compile_options(mylib PRIVATE /W4 /utf-8)
else()
  target_compile_options(mylib PRIVATE -Wall -Wextra -Wpedantic)
endif()
```

`/utf-8` 告诉 MSVC 源文件和执行字符集均使用 UTF-8。源文件里有中文注释/字符串时非常重要。

### 5.4 编译选项与语言特性区别

- `target_compile_features(tgt PUBLIC cxx_std_17)`：声明语言标准需求，可被下游继承。
- `target_compile_options(tgt PRIVATE ...)`：传递编译器命令行选项。
- `target_compile_definitions(tgt PRIVATE FOO=1)`：传递宏定义。
- `add_compile_options(...)`：对当前目录及后续目标生效，不推荐全局滥用。

### 5.5 交叉编译与工具链文件

```cmake
# toolchain.cmake 中设置
set(CMAKE_SYSTEM_NAME Linux)
set(CMAKE_SYSTEM_PROCESSOR aarch64)
set(CMAKE_C_COMPILER aarch64-linux-gnu-gcc)
set(CMAKE_CXX_COMPILER aarch64-linux-gnu-g++)
```

```powershell
cmake -S . -B build -DCMAKE_TOOLCHAIN_FILE=toolchain.cmake
```

---

## 6. 依赖管理

### 6.1 `find_package`

```cmake
find_package(Threads REQUIRED)
find_package(LLVM REQUIRED CONFIG)
find_package(MLIR REQUIRED CONFIG)
find_package(Protobuf REQUIRED COMPONENTS libprotobuf)
```

两种模式：

- **CONFIG 模式**：查找第三方提供的 `<Package>Config.cmake`，现代库推荐。
- **MODULE 模式**：使用 CMake 自带或自定义 `Find<Package>.cmake`。

常用变量：

- `CMAKE_PREFIX_PATH`：查找前缀路径列表。
- `<Package>_DIR`：直接指定 Config 文件所在目录。
- `find_package` 成功后可链接 imported target，如 `LLVM::LLVM`、`MLIR::MLIRIR`、`Threads::Threads`。

```powershell
cmake -S . -B build -DCMAKE_PREFIX_PATH="D:/LLVM/install"
# 或
cmake -S . -B build -DLLVM_DIR="D:/llvm-build/lib/cmake/llvm" -DMLIR_DIR="D:/llvm-build/lib/cmake/mlir"
```

### 6.2 `FetchContent`

适合拉取小型头文件库或构建期依赖：

```cmake
include(FetchContent)
FetchContent_Declare(
  googletest
  GIT_REPOSITORY https://github.com/google/googletest.git
  GIT_TAG v1.14.0
  GIT_SHALLOW TRUE
)
FetchContent_MakeAvailable(googletest)
```

### 6.3 `ExternalProject`

适合构建独立的外部项目或工具，用法更复杂，通常用于下载/构建不在同一 CMake 配置阶段的依赖。

其他方式：

- `add_subdirectory(third_party/xxx)`：直接并入构建，适合随仓库携带的依赖。
- `find_package` + imported target：最推荐的系统/预编译依赖接入方式。
- `pkg_check_modules`：接入使用 pkg-config 的库。

### 6.4 依赖接入基本原则

- 优先使用目标化依赖（imported/alias target），避免手写 `include_directories`/`link_directories`。
- 区分 `PUBLIC` 与 `PRIVATE`，避免把内部依赖泄露给下游。
- 固定版本/commit，保证可复现构建。
- 不要把大型预编译依赖直接提交进 Git（如本地 `llvm-project/`、`llvm-build/` 应在 `.gitignore` 中）。

---

## 7. 测试、安装与打包

### 7.1 CTest

```cmake
include(CTest)
enable_testing()

add_executable(test_tensor tests/test_tensor.cpp)
target_link_libraries(test_tensor PRIVATE mylib)
add_test(NAME tensor_basic COMMAND test_tensor)
```

运行：

```powershell
ctest --test-dir build -C Release --output-on-failure
```

GoogleTest 集成：

```cmake
include(GoogleTest)
gtest_discover_tests(test_tensor)
```

其他常用选项：

- `set_tests_properties(test_name PROPERTIES TIMEOUT 30)`
- `ctest -R <regex>`：按名称过滤。
- `ctest -V` / `--output-on-failure`：查看失败输出。

### 7.2 安装规则

```cmake
include(GNUInstallDirs)

install(TARGETS mylib
  EXPORT mylibTargets
  ARCHIVE DESTINATION ${CMAKE_INSTALL_LIBDIR}
  LIBRARY DESTINATION ${CMAKE_INSTALL_LIBDIR}
  RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR}
  INCLUDES DESTINATION ${CMAKE_INSTALL_INCLUDEDIR}
)

install(DIRECTORY include/ DESTINATION ${CMAKE_INSTALL_INCLUDEDIR})
```

### 7.3 导出与 Config 文件

供其他 CMake 项目通过 `find_package(mylib CONFIG REQUIRED)` 使用：

```cmake
include(CMakePackageConfigHelpers)

install(EXPORT mylibTargets
  FILE mylibTargets.cmake
  NAMESPACE mylib::
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mylib
)

configure_package_config_file(
  cmake/mylibConfig.cmake.in
  ${CMAKE_CURRENT_BINARY_DIR}/mylibConfig.cmake
  INSTALL_DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mylib
)

write_basic_package_version_file(
  ${CMAKE_CURRENT_BINARY_DIR}/mylibConfigVersion.cmake
  VERSION ${PROJECT_VERSION}
  COMPATIBILITY SameMajorVersion
)

install(FILES
  ${CMAKE_CURRENT_BINARY_DIR}/mylibConfig.cmake
  ${CMAKE_CURRENT_BINARY_DIR}/mylibConfigVersion.cmake
  DESTINATION ${CMAKE_INSTALL_LIBDIR}/cmake/mylib
)
```

### 7.4 CPack 打包

```cmake
include(CPack)
```

```powershell
cpack --config build/CPackConfig.cmake -G ZIP
```

### 7.5 CMake Presets

可以用 `CMakePresets.json` 统一团队配置，避免每个人手敲不同参数：

```json
{
  "version": 6,
  "configurePresets": [
    {
      "name": "release",
      "generator": "Ninja",
      "binaryDir": "${sourceDir}/build/release",
      "cacheVariables": {
        "CMAKE_BUILD_TYPE": "Release",
        "CMAKE_CXX_STANDARD": "17"
      }
    }
  ],
  "buildPresets": [
    {
      "name": "release",
      "configurePreset": "release"
    }
  ]
}
```

```powershell
cmake --preset release
cmake --build --preset release
```

个人覆盖配置放在 `CMakeUserPresets.json`，通常加入 `.gitignore`。

---

## 8. LLVM / MLIR 工程中的 CMake 实践

### 8.1 核心模块

LLVM/MLIR 提供大量 CMake 辅助模块：

| 模块/命令 | 作用 |
|---|---|
| `AddLLVM.cmake` | `add_llvm_executable`、`add_llvm_library` 等 |
| `AddMLIR.cmake` | `add_mlir_dialect`、`add_mlir_dialect_library`、`add_mlir_library` 等 |
| `TableGen.cmake` | 调用 `mlir-tblgen`/`llvm-tblgen` 生成 `.inc` |
| `HandleLLVMOptions.cmake` | LLVM 统一编译选项、RTTI/异常等设置 |
| `LLVMConfig.cmake` | 提供 `LLVM_*` 变量和 imported targets |
| `MLIRConfig.cmake` | 提供 `MLIR_*` 变量、目录和 imported targets |

### 8.2 独立（Out-of-tree）MLIR 工程基本结构

```cmake
cmake_minimum_required(VERSION 3.20)
project(my_mlir LANGUAGES CXX C)

find_package(MLIR REQUIRED CONFIG)
message(STATUS "Using MLIRConfig.cmake in: ${MLIR_DIR}")
message(STATUS "Using LLVMConfig.cmake in: ${LLVM_DIR}")

list(APPEND CMAKE_MODULE_PATH "${MLIR_CMAKE_DIR}")
list(APPEND CMAKE_MODULE_PATH "${LLVM_CMAKE_DIR}")

include(TableGen)
include(AddLLVM)
include(AddMLIR)
include(HandleLLVMOptions)

set(LLVM_INCLUDE_DIRS ${LLVM_INCLUDE_DIRS})
include_directories(${LLVM_INCLUDE_DIRS})
add_definitions(${LLVM_DEFINITIONS})

add_subdirectory(include)
add_subdirectory(lib)
add_subdirectory(tools)
```

配置示例：

```powershell
cmake -S . -B build -G "Visual Studio 18 2026" `
  -DMLIR_DIR="D:/llvm-build/lib/cmake/mlir" `
  -DLLVM_DIR="D:/llvm-build/lib/cmake/llvm"
```

### 8.3 方言与 Op 的 TableGen 组织

`include/mini/CMakeLists.txt`：

```cmake
add_mlir_dialect(MiniOps mini)
```

注意：`add_mlir_dialect` 要求 `.td` 文件位于当前 CMake 目录下，否则 TableGen 找不到文件。

库 target：

```cmake
add_mlir_dialect_library(MLIRMini
  Dialect.cpp
  MiniPasses.cpp

  ADDITIONAL_HEADER_DIRS
  ${PROJECT_SOURCE_DIR}/include/mini

  DEPENDS
  MLIRMiniOpsIncGen

  LINK_LIBS PUBLIC
  MLIRIR
  MLIRSideEffectInterfaces
  MLIRArithDialect
  MLIRFuncDialect
  MLIRSCFDialect
  MLIRMemRefDialect
  MLIRLinalgDialect
  MLIRTensorDialect
  MLIRMathDialect
  MLIRTransforms
)
```

工具 target：

```cmake
add_llvm_executable(mini-opt mini-opt.cpp PARTIAL_SOURCES_INTENDED)
llvm_update_compile_flags(mini-opt)
target_link_libraries(mini-opt PRIVATE
  MLIRMini
  MLIROptLib
  MLIRRegisterAllPasses
)
mlir_check_all_link_libraries(mini-opt)
```

要点：

- `PARTIAL_SOURCES_INTENDED`：同一目录下多个 `add_llvm_executable` 时，LLVM 的 CMake 要求显式声明，避免每个 executable 都尝试吸收目录里的全部源文件。
- `mlir_check_all_link_libraries`：检查 target 是否直接声明了所需 MLIR 库，避免隐式依赖。
- `getDependentDialects` 等运行期依赖仍需在 C++ 代码中正确注册；CMake 链接库和 dialect 注册是两件事。
- 源文件含中文且使用 MSVC 时，在顶层添加：

```cmake
if(MSVC)
  add_compile_options(/utf-8)
endif()
```

### 8.4 LLVM/MLIR 常用变量

| 变量 | 含义 |
|---|---|
| `LLVM_DIR` | LLVMConfig.cmake 所在目录 |
| `MLIR_DIR` | MLIRConfig.cmake 所在目录 |
| `MLIR_CMAKE_DIR` | MLIR CMake 模块目录 |
| `LLVM_CMAKE_DIR` | LLVM CMake 模块目录 |
| `LLVM_INCLUDE_DIRS` | LLVM/MLIR 头文件目录 |
| `LLVM_LIBRARY_DIRS` | 库目录 |
| `MLIR_TABLEGEN_EXE` | `mlir-tblgen` 路径 |

### 8.5 TableGen 生成文件

`add_mlir_dialect` 会生成类似：

- `MiniOps.h.inc`
- `MiniOps.cpp.inc`
- `MiniOpsDialect.h.inc`
- `MiniOpsDialect.cpp.inc`
- `MiniOpsTypes.h.inc` / `MiniOpsTypes.cpp.inc`

使用方式：

```cpp
#include "mini/MiniOpsDialect.h.inc"
#define GET_OP_CLASSES
#include "mini/MiniOps.h.inc"
```

C++ 中参与编译的 `.cpp` 必须依赖对应 `IncGen` target，通常通过 `DEPENDS MLIRMiniOpsIncGen` 或 `add_mlir_dialect_library` 的自动依赖机制解决。

---

## 9. 调试与排错

### 9.1 CMake 调试命令

```powershell
# 跟踪每条 CMake 命令（--trace-expand 会展开变量）
cmake -S . -B build --trace
cmake -S . -B build --trace-expand

# 调试 find_package/find_path 查找过程
cmake -S . -B build --debug-find

# 生成 compile_commands.json
cmake -S . -B build -DCMAKE_EXPORT_COMPILE_COMMANDS=ON

# 构建时查看完整编译命令
cmake --build build --verbose
# 或
cmake --build build -- -v
```

在 `CMakeLists.txt` 中临时打印：

```cmake
message(STATUS "CMAKE_CXX_COMPILER=${CMAKE_CXX_COMPILER}")
message(STATUS "sources=${SRCS}")
message(STATUS "target link libs=$<TARGET_PROPERTY:mylib,LINK_LIBRARIES>")

file(GENERATE OUTPUT ${CMAKE_BINARY_DIR}/debug_config.txt CONTENT
  "CONFIG=$<CONFIG>\nCXX=$<TARGET_PROPERTY:mylib,CXX_COMPILER_ID>\n"
)
```

### 9.2 常见错误与原因

| 现象 | 常见原因 |
|---|---|
| `CMake Error: The source directory ... does not contain CMakeLists.txt` | `-S` 路径错误或目录不对 |
| `No CMAKE_CXX_COMPILER could be found` | 未安装编译器/VS 工作负载，或生成器不匹配 |
| `Could not find a package configuration file provided by "MLIR"` | 未设置 `MLIR_DIR`/`CMAKE_PREFIX_PATH` |
| `add_mlir_dialect` 找不到 `.td` | `.td` 不在调用 `add_mlir_dialect` 的当前 CMake 目录 |
| `multiple definition` / ODR 错误 | 头文件定义非 inline 变量/函数，或重复链接库 |
| `unresolved external symbol` | 忘记链接库/依赖顺序不对/C++ 与 C 链接名不匹配（`extern "C"`） |
| MSVC 把中文注释解析成乱码导致编译错误 | 缺少 `/utf-8` |
| 修改 `CMakeLists.txt` 后没生效 | 需要重新执行配置；或使用了错误构建目录/缓存 |
| 多配置生成器下找不到产物 | 产物在 `build/<Config>/`，应通过 `--config Release` 构建 |
| `find_package` 找到了旧版本 | `CMAKE_PREFIX_PATH`/`<Pkg>_DIR` 指向错误位置；查看 `CMakeCache.txt` |

### 9.3 `CMakeCache.txt` 清理

```powershell
# 删除构建目录重新配置（最简单）
Remove-Item -Recurse -Force build

# 或者使用 CMake 3.24+ 的 --fresh
cmake --fresh -S . -B build
```

不要直接手改 `CMakeCache.txt` 中的路径，除非明确排查构建问题。

---

## 10. 最佳实践与反模式

### 10.1 推荐

- 使用 out-of-source 构建，构建目录加入 `.gitignore`。
- 使用 `target_*` 命令描述依赖与使用要求。
- 公开头文件路径放 `PUBLIC include`，内部实现头文件放 `PRIVATE src`。
- 依赖使用带命名空间的 imported target。
- 显式列出源文件；不要无脑使用 `file(GLOB)`（新增文件不会自动触发重新配置）。
- 使用 `CMAKE_CXX_STANDARD_REQUIRED ON` 与 `CMAKE_CXX_EXTENSIONS OFF`。
- 为测试使用 CTest，为对外发布使用 install/export。
- 使用 Presets 固定团队配置。
- 对 warning、sanitizer、LTO 提供 `option()` 开关，便于 Debug 与 Release 切换。
- 跨平台路径用 `${CMAKE_CURRENT_SOURCE_DIR}` 等变量，避免硬编码盘符。

### 10.2 反模式

- 在源码目录直接 `cmake .` 造成 in-source build 污染。
- 大量使用全局 `include_directories`、`link_libraries`、`add_definitions`。
- 硬编码 `D:/xxx` 路径到 `CMakeLists.txt`。
- 不区分 `PUBLIC` 和 `PRIVATE`，把所有依赖暴露给下游。
- 把大型依赖（如 `llvm-project/`、`llvm-build/`）提交到仓库。
- 使用 `file(GLOB)` 且不设置 `CONFIGURE_DEPENDS`。
- 用 `message(FATAL_ERROR)` 做正常可选逻辑分支。
- 忽略多配置生成器的 `--config` 参数。

---

## 11. 常用代码模板

### 11.1 多子目录项目

```text
project/
├─ CMakeLists.txt
├─ include/
│  └─ mylib/tensor.h
├─ src/
│  ├─ CMakeLists.txt
│  └─ tensor.cpp
├─ tests/
│  ├─ CMakeLists.txt
│  └─ test_tensor.cpp
└─ tools/
   ├─ CMakeLists.txt
   └─ main.cpp
```

顶层：

```cmake
cmake_minimum_required(VERSION 3.20)
project(mylib LANGUAGES CXX)

set(CMAKE_CXX_STANDARD 17)
set(CMAKE_CXX_STANDARD_REQUIRED ON)
set(CMAKE_CXX_EXTENSIONS OFF)

include(GNUInstallDirs)
include(CTest)

add_subdirectory(src)
if(BUILD_TESTING)
  add_subdirectory(tests)
endif()
add_subdirectory(tools)
```

`src/CMakeLists.txt`：

```cmake
add_library(mylib STATIC tensor.cpp)
target_include_directories(mylib PUBLIC ${PROJECT_SOURCE_DIR}/include)
```

`tools/CMakeLists.txt`：

```cmake
add_executable(my_tool main.cpp)
target_link_libraries(my_tool PRIVATE mylib)
```

### 11.2 条件编译与宏

```cmake
option(MYLIB_ENABLE_SANITIZER "Enable ASan/UBSan" OFF)

add_library(mylib STATIC tensor.cpp)
if(MYLIB_ENABLE_SANITIZER AND NOT MSVC)
  target_compile_options(mylib PRIVATE -fsanitize=address,undefined)
  target_link_options(mylib PRIVATE -fsanitize=address,undefined)
endif()
```

### 11.3 带测试和基准的 targets

```cmake
add_executable(test_tensor tests/test_tensor.cpp)
target_link_libraries(test_tensor PRIVATE mylib GTest::gtest_main)
include(GoogleTest)
gtest_discover_tests(test_tensor)

add_executable(bench_tensor bench/bench_tensor.cpp)
target_link_libraries(bench_tensor PRIVATE mylib benchmark::benchmark)
```

---

## 12. 动手实践与验收标准

### 12.1 实践任务

1. 用 CMake 创建 C++17 项目，包含一个静态库和一个可执行文件，使用 `target_*` 正确设置 include 路径和 C++ 标准。
2. 加入 `tests/` 子目录，接入 CTest，至少写 3 个测试并运行 `ctest --output-on-failure`。
3. 加入 `option()` 控制是否启用警告（`/W4` 或 `-Wall -Wextra`）和 `/utf-8`。
4. 使用 `install()` 安装头文件、库和可执行文件到 `install/` 前缀。
5. 编写 `CMakePresets.json`，支持 Debug/Release 两套配置。
6. 尝试使用 `FetchContent` 接入 GoogleTest，或使用 `find_package` 接入本机已安装的包。
7. 阅读 `05-mlir/CMakeLists.txt`，说明 `add_mlir_dialect`、`add_mlir_dialect_library`、`PARTIAL_SOURCES_INTENDED`、`/utf-8` 各自解决什么问题。
8. 用 `--trace-expand` 观察配置过程，解释为什么修改 `.td` 后会触发 TableGen 重新生成。

### 12.2 验收标准

- [ ] 能解释 CMake 的配置阶段、生成阶段和构建阶段分别做什么。
- [ ] 能独立编写现代 CMake：使用 `target_*`、`PUBLIC/PRIVATE/INTERFACE`、命名空间 target。
- [ ] 能区分单配置与多配置生成器，并正确传递 `--config`。
- [ ] 能使用 `find_package` 接入外部依赖，或用 `FetchContent` 引入依赖。
- [ ] 能为项目添加 CTest 测试、install 规则和 Presets。
- [ ] 能读懂 LLVM/MLIR 风格的 CMake 文件，理解 TableGen 生成目标与库依赖关系。
- [ ] 能定位常见 CMake 错误：找不到包、生成器不一致、路径/编译选项污染、多配置产物路径错误。

---

## 13. 速查表

```cmake
# 最小项目
cmake_minimum_required(VERSION 3.20)
project(app LANGUAGES CXX)

# 目标
add_executable(app main.cpp)
add_library(core STATIC core.cpp)

# 使用要求
target_include_directories(core PUBLIC include PRIVATE src)
target_compile_features(core PUBLIC cxx_std_17)
target_compile_definitions(core PRIVATE CORE_EXPORTS)
target_compile_options(core PRIVATE $<$<CXX_COMPILER_ID:MSVC>:/W4 /utf-8>)
target_link_libraries(app PRIVATE core)

# 依赖
find_package(Threads REQUIRED)
target_link_libraries(core PUBLIC Threads::Threads)

find_package(MLIR REQUIRED CONFIG)
list(APPEND CMAKE_MODULE_PATH "${MLIR_CMAKE_DIR}" "${LLVM_CMAKE_DIR}")
include(TableGen)
include(AddLLVM)
include(AddMLIR)
include(HandleLLVMOptions)

# 测试
include(CTest)
add_test(NAME basic COMMAND app)

# 安装
include(GNUInstallDirs)
install(TARGETS app RUNTIME DESTINATION ${CMAKE_INSTALL_BINDIR})
```

常用命令：

```powershell
cmake -S . -B build -G Ninja -DCMAKE_BUILD_TYPE=Release
cmake --build build --parallel
ctest --test-dir build --output-on-failure
cmake --install build --prefix install
cmake --fresh -S . -B build
cmake -S . -B build --trace-expand
```

> 相关笔记：[C++ 基础与现代特性](C++基础与现代特性.md) · [AI 编译器工程师学习路线](AI编译器工程师学习路线.md)
