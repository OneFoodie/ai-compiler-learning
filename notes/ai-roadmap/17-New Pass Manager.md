# New Pass Manager

熟悉 · 17/38 · [图谱](README.md)

## 核心原理

变换后只能保留仍有效的分析结果。

## 项目阅读入口

[03-llvm-newpm/src/pipeline.cpp](../../03-llvm-newpm/src/pipeline.cpp)

## 动手验证

追踪一个修改CFG的Pass，核对支配树更新或失效。

## 复盘记录

- 输入与预期结果
- 实际输出或推导过程
- 改变一个前提后，变换后只能保留仍有效的分析结果这一判断如何影响实验结果？

[MLIR方言](16-MLIR方言.md) ← 学习顺序 → [GVN](18-GVN.md)
