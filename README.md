# AI Compiler Learning

面向 AI 编译器方向的项目驱动学习工程，包含五个递进子项目、学习笔记与系统化学习路线：

| 目录 | 内容 |
|---|---|
| [01-mini-compiler](01-mini-compiler/README.md) | P1：C++17 迷你编译器（词法/语法/语义/栈式字节码/VM，72 个单测） |
| [02-llvm-pass](02-llvm-pass/README.md) | P2：迷你语言 → LLVM IR 生成器 + 自研文本 IR 优化器 `mini_opt`（mem2reg / inline / SCEV+unroll / GVN / LICM / LSR / LAA / SCCP 等） |
| [03-llvm-newpm](03-llvm-newpm/README.md) | P2 进阶：基于本地 LLVM 24 源码的 New Pass Manager 实现（global-to-ssa / mem2reg / inline / GVN / LICM / LSR / fold / DCE / SCCP / ADCE / unroll / loop-vectorize，48 个测试） |
| [04-asm-insight](04-asm-insight/) | 汇编学习工具：C# WinForms 反汇编/指令语义解释界面（PE 按需解析 + Iced.Intel） |
| [05-mlir](05-mlir/README.md) | P3：MLIR 学习工程，自定义 `mini` dialect + `mini-opt` + C 风格子集前端 `mini-frontend`（P3-5 扩展 tensor/linalg/memref 与量化） |
| [notes](notes/P1-迷你编译器-知识图谱与学习指南.md) | 知识图谱、学习路线与 P1~P3 进度记录 |
| [notes/study](notes/study/README.md) | AI 编译器工程师学习路线（7 个阶段、24 周计划、5 个专业方向）及 C++/CMake 配套笔记 |

## AI 编译器工程师学习路线

完整学习要求、资料链接、实践任务与验收标准见 [notes/study/AI编译器工程师学习路线.md](notes/study/AI编译器工程师学习路线.md)。

- **首轮规划**：24 周，每周约 10 小时（约 240 小时）。
- **精通阶段**：持续深入，以“能够独立解决企业实际工程问题”为最终衡量标准。
- **每个阶段均包含**：学什么/为什么学、学习顺序、官方资料及教程链接、动手实践任务、掌握程度及验收标准、企业实际工作中的应用。
- **五个专业发展方向**：编译器前端、中端优化、硬件后端、推理运行时、大模型编译。

| 阶段 | 学习内容 | 建议周期 |
|---|---|---|
| 入门 | C++、Python、计算机体系结构、张量计算 | 4 周 |
| 基础 | 编译原理、IR、SSA、计算图、Pass | 4 周 |
| 进阶 | PyTorch、TorchDynamo、TorchInductor | 4 周 |
| 高级 | LLVM、MLIR、编译优化、代码生成 | 4 周 |
| 专业 | Triton、GPU、NPU、硬件性能优化 | 4 周 |
| 实战 | 企业级项目、性能分析、精度验证 | 4 周 |
| 精通 | 编译器架构、深度优化、大模型编译 | 持续深入 |

## 说明

- 各子项目均有独立的构建脚本（`build.cmd` / `build.ps1`）与 README。
- `03-llvm-newpm` 依赖本地构建的 LLVM 24（`llvm-build/` 与 `llvm-project/` 不入库）；配置与构建命令见其 README。
- 示例产物与文档中的二进制/IR 对比结果均可通过各项目 `scripts/` 复现。
