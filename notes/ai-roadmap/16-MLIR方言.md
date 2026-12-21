# MLIR方言

入门 · 16/38 · [图谱](README.md)

## 核心原理

操作约束定义合法输入输出。

## 项目阅读入口

[05-mlir/lib/Dialect.cpp](../../05-mlir/lib/Dialect.cpp)

## 动手验证

把权重首维改为5，记录是否捕获归约维不匹配。

## 复盘记录

- 输入与预期结果
- 实际输出或推导过程
- 改变一个前提后，操作约束定义合法输入输出这一判断如何影响实验结果？

[汇编与ABI](15-汇编与ABI.md) ← 学习顺序 → [New Pass Manager](17-New Pass Manager.md)
