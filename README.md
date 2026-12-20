# AI Compiler Learning

面向 AI 编译器方向的项目驱动学习工程，包含三个递进子项目与学习笔记：

| 目录 | 内容 |
|---|---|
| [01-mini-compiler](01-mini-compiler/README.md) | P1：C++17 迷你编译器（词法/语法/语义/栈式字节码/VM，72 个单测） |
| [02-llvm-pass](02-llvm-pass/README.md) | P2：迷你语言 → LLVM IR 生成器 + 自研文本 IR 优化器 `mini_opt`（mem2reg / inline / SCEV+unroll / GVN / LICM / LSR / LAA / SCCP 等） |
| [03-llvm-newpm](03-llvm-newpm/README.md) | P2 进阶：基于本地 LLVM 24 源码的 New Pass Manager 实现（global-to-ssa / mem2reg / inline / GVN / LICM / LSR / fold / DCE / SCCP / ADCE / unroll / loop-vectorize，48 个测试） |
| [04-asm-insight](04-asm-insight/) | 汇编学习工具：C# WinForms 反汇编/指令语义解释界面（PE 按需解析 + Iced.Intel） |
| [05-mlir](05-mlir/README.md) | P3：MLIR 学习工程，自定义 `mini` dialect + `mini-opt` + C 风格子集前端 `mini-frontend`（P3-5 扩展 tensor/linalg/memref 与量化） |
| [notes](notes/P1-迷你编译器-知识图谱与学习指南.md) | 知识图谱、学习路线与 P1~P3 进度记录 |

## 说明

- 各子项目均有独立的构建脚本（`build.cmd` / `build.ps1`）与 README。
- `03-llvm-newpm` 依赖本地构建的 LLVM 24（`llvm-build/` 与 `llvm-project/` 不入库）；配置与构建命令见其 README。
- 示例产物与文档中的二进制/IR 对比结果均可通过各项目 `scripts/` 复现。
