# 01-mini-compiler

P1 迷你编译器：用 C++17 实现一个支持变量、分支、循环、函数的迷你语言，编译为栈式字节码并由 VM 执行。

语言规范、字节码设计与验收用例见 [docs/需求设计文档.md](docs/需求设计文档.md)。

## 环境

- Visual Studio（MSVC，当前机器已安装 Visual Studio 18 Community，自带 CMake）
- C++17
- 测试框架为仓库自带的 [tests/test_framework.h](tests/test_framework.h)，零外部依赖，离线可用

## 构建与测试

在 `01-mini-compiler` 目录下运行（推荐用 `build.cmd`，不受 PowerShell 执行策略限制）：

```powershell
.\build.cmd                  # Debug：配置 + 构建 + 跑测试
.\build.cmd -Config Release  # Release 构建
.\build.cmd -Clean           # 清空 build 目录后重新构建
.\build.cmd -SkipTests       # 只构建，不跑测试
```

也可以直接调用脚本（会绕过当前进程的执行策略）：

```powershell
powershell -NoProfile -ExecutionPolicy Bypass -File .\build.ps1 -Config Release
```

`build.ps1` 会自动定位 PATH 中的 `cmake`，找不到时从 Visual Studio 安装目录查找。

产物位置（Visual Studio 多配置生成器）：

- 可执行文件：`build\Debug\mini.exe`
- 测试程序：`build\Debug\mini_tests.exe`

手动运行（若 `cmake` 不在 PATH，用 Visual Studio 自带路径）：

```powershell
& "<VS 安装目录>\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" -S . -B build
& "<VS 安装目录>\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\cmake.exe" --build build --config Debug
& "<VS 安装目录>\Common7\IDE\CommonExtensions\Microsoft\CMake\CMake\bin\ctest.exe" --test-dir build -C Debug --output-on-failure
```

## 目录结构

```text
01-mini-compiler/
├─ CMakeLists.txt
├─ build.ps1 / build.cmd
├─ docs/
│  └─ 需求设计文档.md
├─ include/mini/
│  ├─ value.h               # Value 类型
│  ├─ token.h               # Token 定义
│  ├─ diagnostic.h          # 错误收集与输出
│  ├─ lexer.h / ast.h       # 词法分析与 AST
│  ├─ parser.h              # 语法分析
│  ├─ resolver.h            # 作用域与变量绑定
│  ├─ chunk.h               # 指令、Chunk、Module、反汇编
│  ├─ compiler.h            # AST -> 字节码
│  └─ vm.h                  # 虚拟机
├─ src/                     # 对应实现 + main.cpp 入口
├─ tests/
│  ├─ test_framework.h      # 轻量测试框架
│  ├─ value_test.cpp / lexer_test.cpp / parser_test.cpp
│  ├─ resolver_test.cpp / compiler_test.cpp / vm_test.cpp
│  ├─ boundary_test.cpp     # 正常 / 临界 / 异常 / 全分支矩阵
│  └─ smoke_test.cpp        # 环境自检用例（可按需删除）
└─ examples/
   ├─ variables.mini        # 变量与作用域示例
   ├─ expressions.mini      # 取模 / 字符串拼接 / 位运算 / 三目 / 赋值表达式示例
   ├─ stress.mini           # 综合压力测试（31 行输出）
   └─ hello.mini            # 完整语言示例（if / while / 递归函数）
```

## 写代码时怎么扩展

- 新增实现文件：加到 `CMakeLists.txt` 的 `mini_core` 源文件列表，头文件放 `include/mini/`。
- 新增测试文件：新建 `tests/xxx_test.cpp`，加到 `mini_tests` 源文件列表。
- 测试写法：

```cpp
#include "test_framework.h"

TEST(lexer_scans_number) {
  CHECK_EQ(42, 42);
  CHECK_TRUE(true);
  CHECK_FALSE(false);
}
```

- 核心库链接到 `mini` 与 `mini_tests`，测试里可直接 `#include "mini/lexer.h"` 等头文件。

## 当前进度

已实现（P1 需求设计文档 §2.1 范围内全部功能）：

- 值类型：`Value = std::variant<Nil, bool, double, std::string>` 及辅助函数
- Token / Lexer：完整词法规则、关键字、注释、错误行列号，支持 `0x` 十六进制整数字面量
- AST / Parser：`let`、`print`、块、`if / else`、`else if`、`while`、`return`、顶层 `fn` 声明、函数调用表达式、赋值表达式、三目 `?:`、取模 `%`、字符串 `+` 拼接、位运算 `& | ^ ~ << >>`、比较、逻辑短路、一元、括号，错误同步恢复
- Resolver：全局 / 块级局部作用域与遮蔽、函数预收集（先调用后声明、相互递归）、函数调用与参数个数检查、`return` 只能在函数体内、未定义变量 / 函数与重复声明检查
- Compiler / VM：局部槽位、全局表、`CALL / RETURN` 调用帧、隐式返回 `nil`、算术 / 取模 / 比较 / 逻辑短路 / 三目 / 位运算 / 字符串拼接、`print`；运行时错误带行列号与调用栈（最大调用深度 256）
- 测试：72 个单测（含词法 / 语法 / 语义 / 反汇编 golden / 端到端 / 参数范围边界矩阵 `tests/boundary_test.cpp`），覆盖 §6 验收用例与正常 / 临界 / 异常 / 全分支场景
- CLI：`mini <source-file>`，退出码 0 / 1 / 2

示例：

- `build\Debug\mini.exe examples\hello.mini`（递归 `fib` + `while`）
- `build\Debug\mini.exe examples\variables.mini`
- `build\Debug\mini.exe examples\expressions.mini`
- `build\Debug\mini.exe examples\stress.mini`（综合压力测试：递归、相互递归、嵌套循环、位运算、三目、短路、赋值表达式、字符串拼接）

## 项目讲述（五段式）

### 1. 背景与目标

P1 是面向 AI 编译器岗位的地基项目：零基础用 C++17 从零实现完整编译链路——**词法 → 语法（AST）→ 语义（变量绑定）→ 字节码 IR → 栈式 VM**。语言支持动态类型（Number / Bool / String / Nil）、变量与块作用域、完整表达式（算术、`%`、字符串拼接、比较、逻辑短路、位运算、三目、赋值、函数调用）、`if / else`、`while`、`return` 与顶层函数（递归 / 相互递归）。明确不做结构体、闭包、优化 pass 与机器码（交给 P2 LLVM），目标是把“源码如何变成可执行表示”走通并用测试锁住。

### 2. 架构与设计

数据流由 `main.cpp` 串联：`源码 → tokenize → parse → resolve → compile → run`，各阶段共用 `DiagnosticSink`，编译期错误不启动 VM。

| 模块 | 文件 | 职责与关键设计 |
|---|---|---|
| 值类型 | `value.h / value.cpp` | `Value = std::variant<Nil, bool, double, std::string>`；`typeName` / `toString` / `valuesEqual` |
| 词法 | `token.h / lexer.cpp` | Token 携带 `line / col / literal`；最长匹配、错误后继续扫描 |
| 语法 | `ast.h / parser.cpp` | `Expr / Stmt / FunctionDecl` 用 `std::variant` + `unique_ptr`；递归下降 + panic-mode 同步恢复 |
| 语义 | `resolver.cpp` | `scopes_` 栈 + `globals_` 表；预收集顶层函数；主程序与每个函数独立槽位计数 |
| 字节码 | `chunk.h / chunk.cpp` | 结构化 `Instruction{op, a, b, line, col}` + 常量池；绝对指令下标；反汇编输出 `main` 与每个 `fn` |
| 代码生成 | `compiler.cpp` | AST → `Chunk`；跳转回填；`let` / 表达式语句补 `POP`；函数末尾补 `NIL; RETURN` |
| 执行 | `vm.cpp` | 值栈 + `CallFrame{chunk, ip, slotBase}`；`CALL` 实参即局部槽位；运行时错误附调用栈，深度上限 256 |
| 入口 | `main.cpp` | 参数与文件读取、管线编排、诊断输出、退出码 0 / 1 / 2 |

### 3. 难点与决策

- **赋值表达式与栈机**：赋值既是语句也可作表达式（`print x = 5;`、`a = b = 7;`）。决策是 `SET_LOCAL / SET_GLOBAL` 写回并**保留栈顶**作为结果，`let` 与表达式语句再补 `POP` 丢弃值。
- **短路与三目**：`&& / || / ?:` 只对必要分支求值，用 `JUMP_IF_FALSE + JUMP` 占位回填；因此 `false && (1 / 0 == 0)` 不会触发除零。
- **函数调用帧**：Resolver 预收集所有顶层函数并分配函数索引，`CALL` 直接按索引调用，天然支持先调用后声明与相互递归；`CALL` 以实参位置为 `slotBase`，`RETURN` 把栈回收到 `slotBase` 后把结果压回调用者栈；隐式返回由编译器补 `NIL; RETURN`。
- **跳转回填**：`if / while / 短路 / 三目` 先发射目标为 `-1` 的跳转占位并记录下标，编译完目标块后用 `codeSize()` 回填；`while` 额外记录 `loopStart` 作为回跳地址。
- **错误处理与边界**：词法、语法、语义、运行时统一 `<file>:<line>:<col>: error: ...`；语法错误同步恢复；运行时错误输出 `at 函数名 (行:列)` 调用栈；无整数类型下位运算统一截断为 `int32`、做范围检查并使用算术右移；大整数打印在 `|x| < 1e15` 时用精确整数格式。

### 4. 数据与验证

- **72 个单测全部通过**（0 failed，总耗时约 0.3s）：值类型、词法、语法、语义、反汇编 golden、VM 端到端与边界矩阵。
- **反汇编 golden test** 2 组：`let x = 1; print x;` 与 `fn add(a, b)`，逐行锁定指令、操作数、常量注释与行列号。
- **综合压力测试** `examples/stress.mini`：31 行输出覆盖递归（`fib`、`fact`、`ack`）、相互递归（`isEven / isOdd`）、嵌套循环、位运算、三目、短路、赋值表达式与字符串拼接；结果与独立 Node oracle 逐行一致，并作为 `vm_stress_program_matches_expected_output` 回归用例。
- **边界矩阵** `tests/boundary_test.cpp`（10 组）：正常 / 临界 / 异常 / 全分支；例如调用深度恰好 256 帧（`down(254)` 通过、`down(255)` 溢出）、`INT32_MIN/MAX`、移位位数 `0 / 31 / 32 / 33 / -1`、29 组语法语义错误、29 组运行时错误。
- 示例输出：`hello.mini → 0 1 1 2 3`，`variables.mini → 7 / 10 / 7 / false / 22`，`expressions.mini` 与 `stress.mini` 均有断言。

### 5. 复盘与边界

- **已知局限 / 取舍**：数值只有 `double`（位运算临时按 `int32` 解释）；不支持数组、结构体、闭包、GC、`break / continue`、复合赋值；没有优化 pass 与机器码；顶层 `let` 按语句顺序初始化，函数在初始化前被调用会读到 `nil`；最大调用深度 256。
- **如果继续做**：P2 将后端替换为 LLVM IR 并编写 pass（常量折叠 / DCE / 活跃变量分析）；语言层按需补 `int / float` 与静态类型标注；工程上补 `git init` 与提交历史、可选 `--tokens` / `--disasm` 调试开关。
- **一分钟讲法**：先用一句话定位项目 → 画五段流水线 → 重点讲 2–3 个难点（调用帧、跳转回填、短路求值）→ 用 72 个测试、256 帧临界值和压力测试数据收尾。

## 学习路线

学习路线与验收标准见 `../notes/P1-迷你编译器-知识图谱与学习指南.md`。
