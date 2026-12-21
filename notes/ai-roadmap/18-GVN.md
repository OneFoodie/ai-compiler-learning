# GVN

熟悉 · 18/38 · [图谱](README.md)

## 核心原理

等价表达式复用还要求原值可用。

## 项目阅读入口

[03-llvm-newpm/src/mini_gvn.cpp](../../03-llvm-newpm/src/mini_gvn.cpp)

## 动手验证

对比分支内部与支配块中的重复加法，标注安全替换位置。

## 复盘记录

- 输入与预期结果
- 实际输出或推导过程
- 改变一个前提后，等价表达式复用还要求原值可用这一判断如何影响实验结果？

[New Pass Manager](17-New Pass Manager.md) ← 学习顺序 → [SCCP](19-SCCP.md)
